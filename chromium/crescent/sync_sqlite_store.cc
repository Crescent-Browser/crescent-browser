// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_sqlite_store.h"

#include <limits.h>
#include <stdlib.h>

#include <string>
#include <string_view>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/strings/escape.h"
#include "build/build_config.h"
#include "sql/initialization.h"
#include "third_party/sqlite/sqlite3.h"

namespace crescent {
namespace {

// A zero-length blob must be bound with sqlite3_bind_zeroblob: sqlite3_bind_blob with a null pointer binds NULL, which the column refuses.
bool BindBlob(sqlite3_stmt* statement, int index, const uint8_t* data, size_t size) {
  if (size > static_cast<size_t>(INT_MAX)) {
    return false;
  }
  if (size == 0) {
    return sqlite3_bind_zeroblob(statement, index, 0) == SQLITE_OK;
  }
  return sqlite3_bind_blob(statement, index, data, static_cast<int>(size), SQLITE_STATIC) == SQLITE_OK;
}

void Release(sqlite3_stmt* statement) {
  sqlite3_reset(statement);
  sqlite3_clear_bindings(statement);
}

}  // namespace

// The C callbacks the core calls. Each returns 0 for success, as crescent_store says.
struct SyncSqliteStore::Callbacks {
  static SyncSqliteStore* Self(void* user) { return static_cast<SyncSqliteStore*>(user); }

  static int Begin(void* user) {
    SyncSqliteStore* self = Self(user);
    if (!self->db_ || self->in_transaction_ || !self->Exec("BEGIN IMMEDIATE")) {
      return 1;
    }
    self->in_transaction_ = true;
    return 0;
  }

  static int Commit(void* user) {
    SyncSqliteStore* self = Self(user);
    if (!self->db_ || !self->in_transaction_) {
      return 1;
    }
    if (!self->Exec("COMMIT")) {
      // A failed commit can leave the transaction open (busy, full disk): end it, so the next Begin starts clean.
      self->Exec("ROLLBACK");
      self->in_transaction_ = false;
      return 1;
    }
    self->in_transaction_ = false;
    return 0;
  }

  static int Rollback(void* user) {
    SyncSqliteStore* self = Self(user);
    if (self->db_ && self->in_transaction_) {
      self->Exec("ROLLBACK");
    }
    self->in_transaction_ = false;
    return 0;
  }

  static int Put(void* user, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    SyncSqliteStore* self = Self(user);
    if (!self->db_ || !self->in_transaction_) {
      return 1;
    }
    sqlite3_stmt* statement = self->Prepare(&self->put_, "INSERT OR REPLACE INTO kv (space, key, value) VALUES (?1, ?2, ?3)");
    if (!statement) {
      return 1;
    }
    const bool bound = sqlite3_bind_text(statement, 1, space, -1, SQLITE_STATIC) == SQLITE_OK && BindBlob(statement, 2, key, key_len) &&
                       BindBlob(statement, 3, value, value_len);
    const bool done = bound && sqlite3_step(statement) == SQLITE_DONE;
    Release(statement);
    return done ? 0 : 1;
  }

  static int Get(void* user, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out) {
    SyncSqliteStore* self = Self(user);
    out->data = nullptr;
    out->size = 0;
    if (!self->db_) {
      return 1;
    }
    sqlite3_stmt* statement = self->Prepare(&self->get_, "SELECT value FROM kv WHERE space = ?1 AND key = ?2");
    if (!statement) {
      return 1;
    }
    int result = 1;
    if (sqlite3_bind_text(statement, 1, space, -1, SQLITE_STATIC) == SQLITE_OK && BindBlob(statement, 2, key, key_len)) {
      const int step = sqlite3_step(statement);
      if (step == SQLITE_DONE) {
        result = 0;  // absent: out->data stays null
      } else if (step == SQLITE_ROW) {
        const size_t size = static_cast<size_t>(sqlite3_column_bytes(statement, 0));
        // malloc'd, as crescent_store says, with a trailing NUL like the in-memory store (the core frees it).
        uint8_t* copy = static_cast<uint8_t*>(malloc(size + 1));
        if (copy) {
          // SQLite hands out (pointer, length); these two spans are that pair, the only place the lengths are taken on trust.
          base::span<uint8_t> to = UNSAFE_BUFFERS(base::span<uint8_t>(copy, size + 1));
          if (size) {
            to.first(size).copy_from(UNSAFE_BUFFERS(base::span<const uint8_t>(static_cast<const uint8_t*>(sqlite3_column_blob(statement, 0)), size)));
          }
          to[size] = 0;
          out->data = copy;
          out->size = size;
          result = 0;
        }
      }
    }
    Release(statement);
    return result;
  }

  static int Del(void* user, const char* space, const uint8_t* key, size_t key_len) {
    SyncSqliteStore* self = Self(user);
    if (!self->db_ || !self->in_transaction_) {
      return 1;
    }
    sqlite3_stmt* statement = self->Prepare(&self->del_, "DELETE FROM kv WHERE space = ?1 AND key = ?2");
    if (!statement) {
      return 1;
    }
    const bool done = sqlite3_bind_text(statement, 1, space, -1, SQLITE_STATIC) == SQLITE_OK && BindBlob(statement, 2, key, key_len) &&
                      sqlite3_step(statement) == SQLITE_DONE;
    Release(statement);
    return done ? 0 : 1;
  }

  static int Scan(void* user, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx) {
    SyncSqliteStore* self = Self(user);
    if (!self->db_) {
      return 1;
    }
    // Keys that start with the prefix are the range [prefix, prefix with its last byte raised): the key index answers it in order.
    std::string upper(reinterpret_cast<const char*>(prefix), prefix_len);
    while (!upper.empty() && static_cast<uint8_t>(upper.back()) == 0xFF) {
      upper.pop_back();
    }
    const bool bounded = !upper.empty();
    if (bounded) {
      upper.back() = static_cast<char>(static_cast<uint8_t>(upper.back()) + 1);
    }
    sqlite3_stmt* statement = nullptr;
    const char* sql = bounded ? "SELECT key, value FROM kv WHERE space = ?1 AND key >= ?2 AND key < ?3 ORDER BY key"
                              : "SELECT key, value FROM kv WHERE space = ?1 AND key >= ?2 ORDER BY key";
    if (sqlite3_prepare_v2(self->db_, sql, -1, &statement, nullptr) != SQLITE_OK) {
      return 1;
    }
    bool ok = sqlite3_bind_text(statement, 1, space, -1, SQLITE_STATIC) == SQLITE_OK && BindBlob(statement, 2, prefix, prefix_len);
    if (ok && bounded) {
      ok = BindBlob(statement, 3, reinterpret_cast<const uint8_t*>(upper.data()), upper.size());
    }
    int result = ok ? 0 : 1;
    while (ok) {
      const int step = sqlite3_step(statement);
      if (step == SQLITE_DONE) {
        break;
      }
      if (step != SQLITE_ROW) {
        result = 1;
        break;
      }
      static const uint8_t kEmpty = 0;
      const void* key = sqlite3_column_blob(statement, 0);
      const void* value = sqlite3_column_blob(statement, 1);
      if (fn(ctx, key ? static_cast<const uint8_t*>(key) : &kEmpty, static_cast<size_t>(sqlite3_column_bytes(statement, 0)),
             value ? static_cast<const uint8_t*>(value) : &kEmpty, static_cast<size_t>(sqlite3_column_bytes(statement, 1))) != 0) {
        result = 1;  // the visitor stopped the scan
        break;
      }
    }
    sqlite3_finalize(statement);
    return result;
  }
};

SyncSqliteStore::SyncSqliteStore() {
  table_ = {};
  table_.struct_size = sizeof(table_);
  table_.user = this;
  table_.begin = Callbacks::Begin;
  table_.commit = Callbacks::Commit;
  table_.rollback = Callbacks::Rollback;
  table_.put = Callbacks::Put;
  table_.get = Callbacks::Get;
  table_.del = Callbacks::Del;
  table_.scan = Callbacks::Scan;
}

SyncSqliteStore::~SyncSqliteStore() {
  Close();
}

bool SyncSqliteStore::Exec(const char* sql) {
  return db_ && sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

sqlite3_stmt* SyncSqliteStore::Prepare(sqlite3_stmt** slot, const char* sql) {
  if (!*slot && sqlite3_prepare_v2(db_, sql, -1, slot, nullptr) != SQLITE_OK) {
    *slot = nullptr;
  }
  return *slot;
}

void SyncSqliteStore::Finalize() {
  for (sqlite3_stmt** slot : {&put_, &get_, &del_}) {
    sqlite3_finalize(*slot);
    *slot = nullptr;
  }
}

bool SyncSqliteStore::IsEmpty() {
  sqlite3_stmt* count = nullptr;
  const bool empty = db_ && sqlite3_prepare_v2(db_, "SELECT count(*) FROM sqlite_schema", -1, &count, nullptr) == SQLITE_OK && sqlite3_step(count) == SQLITE_ROW &&
                     sqlite3_column_int(count, 0) == 0;
  sqlite3_finalize(count);
  return empty;
}

bool SyncSqliteStore::Open(const base::FilePath& path, Access access) {
  Close();
  // Chromium's SQLite is built without auto-initialization. Its VFS wrapper is for sandboxed processes with pre-opened files; this store runs where it can
  // open its own.
  sql::EnsureSqliteInitialized(/*create_wrapper=*/false);
  if (access == Access::kReadOnly) {
    // immutable: SQLite takes the file as one that nothing changes, so it needs no lock, no log and no shared memory, also for a file in WAL mode.
    const std::string address = "file:" + base::EscapePath(path.AsUTF8Unsafe()) + "?mode=ro&immutable=1";
    if (path.empty() || sqlite3_open_v2(address.c_str(), &db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, nullptr) != SQLITE_OK || !Exec("PRAGMA trusted_schema=OFF")) {
      Close();
      return false;
    }
    return true;
  }
  const bool in_memory = path.empty();
  const bool create = access == Access::kCreate;
  if (!in_memory && create) {
    // Create a new file ourselves first, so it is owner-only from its first byte (SQLite gives its -wal file the same mode). An existing file is never opened
    // here: closing any descriptor of a file drops all of this process's POSIX locks on it, including those another connection of ours holds.
    if (base::DirectoryExists(path)) {
      return false;
    }
    if (!base::PathExists(path)) {
      base::File file(path, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
      if (!file.IsValid() && !base::PathExists(path)) {
        return false;
      }
    }
#if BUILDFLAG(IS_POSIX)
    if (!base::SetPosixFilePermissions(path, base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER)) {
      return false;
    }
#endif  // On Windows the file takes the access control list of the Profile directory (the person only).
  }
  // SQLite takes the file name in UTF-8 (the native name is wide on Windows).
  const std::string name = in_memory ? std::string(":memory:") : path.AsUTF8Unsafe();
  if (sqlite3_open_v2(name.c_str(), &db_, SQLITE_OPEN_READWRITE | (create ? SQLITE_OPEN_CREATE : 0), nullptr) != SQLITE_OK) {
    Close();
    return false;
  }
  sqlite3_busy_timeout(db_, 0);
  // Exclusive locking first (the lock is taken at the first access below), then the journal, so no shared-memory file is ever made.
  // secure_delete: what a purge removes (docs/plans/profile-delete-and-snooze-integration.md, step 5) is overwritten with zeros in the file's free pages, not left there.
  bool ok = Exec("PRAGMA locking_mode=EXCLUSIVE") && Exec("PRAGMA synchronous=FULL") && Exec("PRAGMA fullfsync=ON") &&
            Exec("PRAGMA checkpoint_fullfsync=ON") && Exec("PRAGMA trusted_schema=OFF") && Exec("PRAGMA secure_delete=ON");
  if (ok && !in_memory && create) {
    sqlite3_stmt* mode = nullptr;
    ok = sqlite3_prepare_v2(db_, "PRAGMA journal_mode=WAL", -1, &mode, nullptr) == SQLITE_OK && sqlite3_step(mode) == SQLITE_ROW &&
         std::string_view(reinterpret_cast<const char*>(sqlite3_column_text(mode, 0))) == "wal";
    sqlite3_finalize(mode);
  }
  ok = ok && (!create || Exec("CREATE TABLE IF NOT EXISTS kv (space TEXT NOT NULL, key BLOB NOT NULL, value BLOB NOT NULL, PRIMARY KEY (space, key)) WITHOUT ROWID"));
  if (!ok) {
    Close();
    return false;
  }
  return true;
}

bool SyncSqliteStore::TruncateLog() {
  if (!db_ || in_transaction_) {
    return false;
  }
  // The answer is a row (busy, log frames, frames checkpointed); busy 0 means the log is truncated.
  sqlite3_stmt* checkpoint = nullptr;
  if (sqlite3_prepare_v2(db_, "PRAGMA wal_checkpoint(TRUNCATE)", -1, &checkpoint, nullptr) != SQLITE_OK) {
    return false;
  }
  const bool done = sqlite3_step(checkpoint) == SQLITE_ROW && sqlite3_column_int(checkpoint, 0) == 0;
  sqlite3_finalize(checkpoint);
  return done;
}

void SyncSqliteStore::Close() {
  if (db_ && in_transaction_) {
    Exec("ROLLBACK");
  }
  in_transaction_ = false;
  Finalize();
  if (db_) {
    sqlite3_close(db_);
    db_ = nullptr;
  }
}

}  // namespace crescent
