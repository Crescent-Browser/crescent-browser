// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/code_trust_store.h"

#include <stdint.h>
#include <stdlib.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "components/os_crypt/async/common/encryptor.h"
#include <native/core/fs/fs.h>
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {
namespace {

const uint8_t* Bytes(const std::string& text) {
  return reinterpret_cast<const uint8_t*>(text.data());
}

// What a name in the data folder is, without following a link: absent only when the system says there is nothing (ENOENT, ENOTDIR). A failure to look is its own answer.
enum class Seen { kAbsent, kFolder, kFile, kBad };
Seen Look(const base::FilePath& path, std::string* why) {
  int error = 0;
  unsigned long links = 0;
  switch (fs::KindOf(path.AsUTF8Unsafe(), &error, &links)) {
    case fs::PathKind::kAbsent:
      return Seen::kAbsent;
    case fs::PathKind::kFolder:
      return Seen::kFolder;
    case fs::PathKind::kFile:
      if (links > 1) {
        *why = "The file of approvals has more than one name, so it is not used.";
        return Seen::kBad;
      }
      return Seen::kFile;
    case fs::PathKind::kLink:
      *why = "The approvals are kept behind a link, so they are not used.";
      return Seen::kBad;
    case fs::PathKind::kOther:
      *why = "The approvals are kept in something that is not a file, so they are not used.";
      return Seen::kBad;
    case fs::PathKind::kInaccessible:
      break;
  }
  *why = "The approvals cannot be looked at.";
  return Seen::kBad;
}

// One call at a time in this process, on whatever thread: SQLite holds the file exclusively, and two calls at once (a listing and an approval, say) would make one of them fail.
base::Lock& StoreLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

// One open store: the file, the sealing over it, the crypto they use. Closed when it goes. A link or a file with another name where the store (or a file SQLite keeps beside it) is
// is refused before SQLite sees it, and so is a failure to look: "absent" is said only when the system says there is nothing.
class Open {
 public:
  Open(const base::FilePath& path, scoped_refptr<const os_crypt_async::Encryptor> encryptor, bool create) {
    const base::FilePath folder = path.DirName();
    // The user data folder itself is looked at first, as quarantine does: a link there is something put there, and nothing is opened or made through it.
    switch (Look(folder.DirName(), &error_)) {
      case Seen::kFolder:
        break;
      case Seen::kAbsent:
        absent_ = !create;
        if (create) error_ = "The user data folder is not there.";
        return;
      case Seen::kFile:
        error_ = "The user data folder is a file.";
        return;
      case Seen::kBad:
        return;
    }
    switch (Look(folder, &error_)) {
      case Seen::kAbsent:
        if (!create) {
          absent_ = true;
          return;
        }
        if (!base::CreateDirectory(folder) || !base::SetPosixFilePermissions(folder, base::FILE_PERMISSION_USER_MASK)) {
          error_ = "The folder for approvals could not be made.";
          return;
        }
        // What was made is looked at again: it is a folder, and not a link someone put there meanwhile.
        if (Look(folder, &error_) != Seen::kFolder) {
          if (error_.empty()) error_ = "The folder for approvals is not a folder.";
          return;
        }
        break;
      case Seen::kFolder:
        break;
      case Seen::kFile:
        error_ = "The folder for approvals is a file.";
        return;
      case Seen::kBad:
        return;
    }
    const Seen store = Look(path, &error_);
    if (store == Seen::kBad) return;
    if (store == Seen::kFolder) {
      error_ = "The file of approvals is a folder.";
      return;
    }
    if (store == Seen::kAbsent && !create) {
      absent_ = true;
      return;
    }
    // The files SQLite keeps beside the store follow the same rule.
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
      const Seen beside = Look(base::FilePath(path.value() + suffix), &error_);
      if (beside == Seen::kBad) return;
      if (beside == Seen::kFolder) {
        error_ = "A file beside the approvals is a folder.";
        return;
      }
    }
    if (!file_.Open(path)) {
      error_ = "The file of approvals cannot be opened.";
      return;
    }
    sealed_ = std::make_unique<SyncSealedStore>(file_.table(), crypto_.table(), std::move(encryptor), std::vector<std::string>{kCodeTrustSpace, kCodeTrustTxnSpace});
  }
  Open(const Open&) = delete;
  Open& operator=(const Open&) = delete;
  ~Open() {
    sealed_.reset();
    file_.Close();
  }
  bool absent() const { return absent_; }
  bool ok() const { return sealed_ != nullptr; }
  const std::string& error() const { return error_; }
  const crescent_store* table() const { return sealed_->table(); }

 private:
  sync::providers::OpenSslCrypto crypto_;
  SyncSqliteStore file_;
  std::unique_ptr<SyncSealedStore> sealed_;
  bool absent_ = false;
  std::string error_;
};

// "<kind>.<id>", or nothing for a kind or an id that cannot be approved.
std::string KeyOf(config::CodeKind kind, const std::string& id) {
  const std::string name = config::QuarantineItemName(kind, id);
  return config::ParseQuarantineName(name) ? name : std::string();
}

struct Collected {
  std::vector<std::pair<std::string, std::string>> rows;
};
int Collect(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
  static_cast<Collected*>(ctx)->rows.emplace_back(std::string(reinterpret_cast<const char*>(key), key_len), std::string(reinterpret_cast<const char*>(value), value_len));
  return 0;
}

}  // namespace

TrustLookup::TrustLookup() = default;
TrustLookup::TrustLookup(const TrustLookup&) = default;
TrustLookup& TrustLookup::operator=(const TrustLookup&) = default;
TrustLookup::~TrustLookup() = default;
TrustListing::TrustListing() = default;
TrustListing::TrustListing(const TrustListing&) = default;
TrustListing& TrustListing::operator=(const TrustListing&) = default;
TrustListing::~TrustListing() = default;
TransactionLookup::TransactionLookup() = default;
TransactionLookup::TransactionLookup(const TransactionLookup&) = default;
TransactionLookup& TransactionLookup::operator=(const TransactionLookup&) = default;
TransactionLookup::~TransactionLookup() = default;
TransactionListing::TransactionListing() = default;
TransactionListing::TransactionListing(const TransactionListing&) = default;
TransactionListing& TransactionListing::operator=(const TransactionListing&) = default;
TransactionListing::~TransactionListing() = default;

CodeTrustStore::CodeTrustStore(base::FilePath data_folder, scoped_refptr<const os_crypt_async::Encryptor> encryptor)
    : data_folder_(std::move(data_folder)), encryptor_(std::move(encryptor)) {}
CodeTrustStore::~CodeTrustStore() = default;

bool CodeTrustStore::fail_transaction_writes_for_testing_ = false;

base::FilePath CodeTrustStore::StorePath() const {
  return data_folder_.Append(config::kCodeSyncFolderName).Append(config::kCodeTrustStoreName);
}

namespace {

// What one key holds in one space: present with its text, absent, or an error in a sentence.
struct Raw {
  enum class Kind { kPresent, kAbsent, kError };
  Kind kind = Kind::kError;
  std::string value;
  std::string error;
};

// The caller holds StoreLock().
Raw ReadRaw(const base::FilePath& path, const scoped_refptr<const os_crypt_async::Encryptor>& encryptor, const char* space, const std::string& key, const char* what) {
  Raw raw;
  Open open(path, encryptor, /*create=*/false);
  if (open.absent()) {
    raw.kind = Raw::Kind::kAbsent;
    return raw;
  }
  if (!open.ok()) {
    raw.error = open.error();
    return raw;
  }
  const crescent_store* table = open.table();
  crescent_buffer out = {};
  const int rv = table->get(table->user, space, Bytes(key), key.size(), &out);
  const bool present = out.data != nullptr;
  if (present) {
    raw.value.assign(reinterpret_cast<const char*>(out.data), out.size);
    free(out.data);
  }
  if (rv != 0) {
    raw.error = std::string("The ") + what + " for this item cannot be opened.";
    return raw;
  }
  raw.kind = present ? Raw::Kind::kPresent : Raw::Kind::kAbsent;
  return raw;
}

// The caller holds StoreLock().
bool WriteRaw(const base::FilePath& path, const scoped_refptr<const os_crypt_async::Encryptor>& encryptor, const char* space, const std::string& key, const std::string* value,
              std::string* error) {
  Open open(path, encryptor, /*create=*/value != nullptr);
  if (open.absent()) return value == nullptr;  // nothing to take away
  if (!open.ok()) {
    *error = open.error().empty() ? "The file of approvals cannot be opened." : open.error();
    return false;
  }
  const crescent_store* table = open.table();
  if (table->begin(table->user) != 0) {
    *error = "The file of approvals cannot be written.";
    return false;
  }
  const int rv = value ? table->put(table->user, space, Bytes(key), key.size(), Bytes(*value), value->size()) : table->del(table->user, space, Bytes(key), key.size());
  if (rv != 0 || table->commit(table->user) != 0) {
    table->rollback(table->user);
    *error = value ? "The approval could not be written (the key that seals it was not given)." : "The approval could not be taken away.";
    return false;
  }
  return true;
}

// The caller holds StoreLock().
bool ScanRaw(const base::FilePath& path, const scoped_refptr<const os_crypt_async::Encryptor>& encryptor, const char* space, Collected* collected, std::string* error) {
  Open open(path, encryptor, /*create=*/false);
  if (open.absent()) return true;
  if (!open.ok()) {
    *error = open.error();
    return false;
  }
  const crescent_store* table = open.table();
  if (table->scan(table->user, space, nullptr, 0, &Collect, collected) != 0) {
    *error = "The approvals cannot be read to their end.";
    return false;
  }
  return true;
}

}  // namespace

TrustLookup CodeTrustStore::Get(config::CodeKind kind, const std::string& id) {
  TrustLookup lookup;
  const std::string key = KeyOf(kind, id);
  if (key.empty()) {
    lookup.error = "That is not an item that can be approved.";
    return lookup;
  }
  const base::AutoLock lock(StoreLock());
  const Raw raw = ReadRaw(StorePath(), encryptor_, kCodeTrustSpace, key, "approval");
  if (raw.kind == Raw::Kind::kError) {
    lookup.error = raw.error;
    return lookup;
  }
  if (raw.kind == Raw::Kind::kAbsent) {
    lookup.kind = TrustLookup::Kind::kAbsent;
    return lookup;
  }
  const std::optional<config::TrustRecord> record = config::ParseTrustRecord(raw.value);
  if (!record) {
    lookup.error = "The approval for this item is not a valid record.";
    return lookup;
  }
  lookup.kind = TrustLookup::Kind::kPresent;
  lookup.record = *record;
  return lookup;
}

TrustListing CodeTrustStore::List() {
  TrustListing listing;
  const base::AutoLock lock(StoreLock());
  Collected collected;
  if (!ScanRaw(StorePath(), encryptor_, kCodeTrustSpace, &collected, &listing.error)) return listing;
  listing.whole = true;
  for (const auto& [key, value] : collected.rows) {
    const std::optional<config::TrustRecord> record = config::ParseTrustRecord(value);
    if (!record) {
      listing.whole = false;
      listing.error = "An approval is not a valid record.";
      continue;
    }
    listing.records.emplace_back(key, *record);
  }
  return listing;
}

bool CodeTrustStore::CanSeal() const {
  return encryptor_ && encryptor_->IsEncryptionAvailable();
}

bool CodeTrustStore::Put(config::CodeKind kind, const std::string& id, const config::TrustRecord& record, std::string* error) {
  const std::string key = KeyOf(kind, id);
  const std::optional<std::string> value = config::FormatTrustRecord(record);
  if (key.empty() || !value) {
    *error = "That approval is not a valid record.";
    return false;
  }
  const base::AutoLock lock(StoreLock());
  return WriteRaw(StorePath(), encryptor_, kCodeTrustSpace, key, &*value, error);
}

bool CodeTrustStore::Delete(config::CodeKind kind, const std::string& id, std::string* error) {
  const std::string key = KeyOf(kind, id);
  if (key.empty()) {
    *error = "That is not an item that can be approved.";
    return false;
  }
  const base::AutoLock lock(StoreLock());
  return WriteRaw(StorePath(), encryptor_, kCodeTrustSpace, key, nullptr, error);
}

TransactionLookup CodeTrustStore::GetTransaction(config::CodeKind kind, const std::string& id) {
  TransactionLookup lookup;
  const std::string key = KeyOf(kind, id);
  if (key.empty()) {
    lookup.error = "That is not an item that can be approved.";
    return lookup;
  }
  const base::AutoLock lock(StoreLock());
  const Raw raw = ReadRaw(StorePath(), encryptor_, kCodeTrustTxnSpace, key, "record of an approval under way");
  if (raw.kind == Raw::Kind::kError) {
    lookup.error = raw.error;
    return lookup;
  }
  if (raw.kind == Raw::Kind::kAbsent) {
    lookup.kind = TransactionLookup::Kind::kAbsent;
    return lookup;
  }
  const std::optional<config::TrustTransaction> transaction = config::ParseTrustTransaction(raw.value);
  if (!transaction || config::QuarantineItemName(transaction->kind, transaction->id) != key) {
    lookup.error = "The record of an approval under way is not valid.";
    return lookup;
  }
  lookup.kind = TransactionLookup::Kind::kPresent;
  lookup.transaction = *transaction;
  return lookup;
}

TransactionListing CodeTrustStore::ListTransactions() {
  TransactionListing listing;
  const base::AutoLock lock(StoreLock());
  Collected collected;
  if (!ScanRaw(StorePath(), encryptor_, kCodeTrustTxnSpace, &collected, &listing.error)) return listing;
  listing.whole = true;
  for (const auto& [key, value] : collected.rows) {
    const std::optional<config::TrustTransaction> transaction = config::ParseTrustTransaction(value);
    if (!transaction || config::QuarantineItemName(transaction->kind, transaction->id) != key) {
      listing.whole = false;
      listing.error = "A record of an approval under way is not valid.";
      continue;
    }
    listing.transactions.push_back(*transaction);
  }
  return listing;
}

bool CodeTrustStore::PutTransaction(const config::TrustTransaction& transaction, std::string* error) {
  if (fail_transaction_writes_for_testing_) {
    *error = "The record of the approval could not be written.";
    return false;
  }
  const std::string key = KeyOf(transaction.kind, transaction.id);
  const std::optional<std::string> value = config::FormatTrustTransaction(transaction);
  if (key.empty() || !value) {
    *error = "That is not a record of an approval that can be written down.";
    return false;
  }
  const base::AutoLock lock(StoreLock());
  return WriteRaw(StorePath(), encryptor_, kCodeTrustTxnSpace, key, &*value, error);
}

bool CodeTrustStore::DeleteTransaction(config::CodeKind kind, const std::string& id, std::string* error) {
  const std::string key = KeyOf(kind, id);
  if (key.empty()) {
    *error = "That is not an item that can be approved.";
    return false;
  }
  const base::AutoLock lock(StoreLock());
  return WriteRaw(StorePath(), encryptor_, kCodeTrustTxnSpace, key, nullptr, error);
}

}  // namespace crescent
