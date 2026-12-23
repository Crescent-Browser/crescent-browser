// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/secrets_store.h"

#include <stdint.h>
#include <stdlib.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "components/os_crypt/async/common/encryptor.h"
#include <native/core/fs/fs.h>
#include "crescent/secret_source.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {
namespace {

constexpr char kValueSpace[] = "secrets";
constexpr char kAboutSpace[] = "secrets.about";  // in the clear
constexpr char kVersionKey[] = "version";
constexpr char kVersion[] = "1";
constexpr size_t kRevisionBytes = 13;  // of a sealed value: its own version byte and its nonce (sync_sealed_store.h)

bool g_fail_commit = false;

const uint8_t* Bytes(std::string_view text) { return reinterpret_cast<const uint8_t*>(text.data()); }

bool CanSeal(const SecretsStore::Key& key) { return key && key->IsEncryptionAvailable(); }

// One call at a time in this process, on whatever thread: SQLite holds the file exclusively.
base::Lock& StoreLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

// A folder or a file is used only when it is one, looked at without following a link: something put there is not opened, and nothing is made through it.
enum class Seen { kAbsent, kFolder, kFile, kOther };
Seen Look(const base::FilePath& path) {
  int error = 0;
  unsigned long links = 0;
  switch (fs::KindOf(path.AsUTF8Unsafe(), &error, &links)) {
    case fs::PathKind::kAbsent:
      return Seen::kAbsent;
    case fs::PathKind::kFolder:
      return Seen::kFolder;
    case fs::PathKind::kFile:
      return links > 1 ? Seen::kOther : Seen::kFile;
    case fs::PathKind::kLink:
    case fs::PathKind::kOther:
    case fs::PathKind::kInaccessible:
      break;
  }
  return Seen::kOther;
}

// The file, looked at: its version, its names and whether its data key is there. `ok()` is false when there is nothing in it yet (`absent()`), or `state()` says why it is not
// used. Nothing is made or changed before OpenToWrite. The caller holds StoreLock().
class File {
 public:
  explicit File(const base::FilePath& path) : path_(path) {
    const base::FilePath folder = path.DirName();
    if (Look(folder.DirName()) != Seen::kFolder) return;
    const Seen seen = Look(folder);
    if (seen == Seen::kAbsent) SetAbsent();
    if (seen != Seen::kFolder) return;
    const Seen file = Look(path);
    if (file == Seen::kAbsent) SetAbsent();
    if (file != Seen::kFile) return;
    // A log or a journal with something in it is what a crash left: SQLite has to fold it in before the file can be read.
    bool interrupted = false;
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
      const base::FilePath beside(path.value() + suffix);
      const Seen what = Look(beside);
      if (what != Seen::kAbsent && what != Seen::kFile) return;
      if (what == Seen::kFile && base::GetFileSize(beside).value_or(1) > 0) interrupted = true;
    }
    if (!store_.Open(path, interrupted ? SyncSqliteStore::Access::kExisting : SyncSqliteStore::Access::kReadOnly)) return;
    if (store_.IsEmpty()) {
      SetAbsent();  // the first Add ended before it wrote anything
      return;
    }
    std::optional<std::string> version;
    std::optional<std::string> data_key;
    if (!Get(store_.table(), kAboutSpace, kVersionKey, &version) || !Get(store_.table(), SyncSealedStore::kKeySpace, SyncSealedStore::kKeyName, &data_key) || !ReadNames()) return;
    if (version && *version != kVersion) {
      state_ = SecretsState::kNewer;
      return;
    }
    // The version is written with the first secret, in one step. Names with no version were not written by this.
    if (!version && !revisions_.empty()) return;
    has_data_key_ = data_key.has_value();
    state_ = SecretsState::kOk;
    open_ = true;
  }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  ~File() { store_.Close(); }

  bool ok() const { return open_; }
  bool absent() const { return absent_; }
  SecretsState state() const { return state_; }
  const std::map<std::string, std::string>& revisions() const { return revisions_; }
  // There are values and the data key they were sealed with is gone: none of them opens again, and one sealed with a new key beside them would hide that.
  bool LostItsKey() const { return !revisions_.empty() && !has_data_key_; }
  SyncSqliteStore& store() { return store_; }

  // After the look, and only when it is ok() or absent(): then the folder, the file and its table are made.
  bool OpenToWrite() {
    if (!absent_) return store_.Open(path_, SyncSqliteStore::Access::kExisting);
    store_.Close();
    const base::FilePath folder = path_.DirName();
    if (Look(folder) == Seen::kAbsent && (!base::CreateDirectory(folder) || !base::SetPosixFilePermissions(folder, base::FILE_PERMISSION_USER_MASK))) return false;
    return Look(folder) == Seen::kFolder && store_.Open(path_);
  }

  // False: it could not be read. No value: there is none.
  static bool Get(const crescent_store* table, const char* space, std::string_view key, std::optional<std::string>* value) {
    crescent_buffer out = {};
    if (table->get(table->user, space, Bytes(key), key.size(), &out) != 0) return false;
    if (!out.data) return true;
    // The store's own memory, given to this: read, then written over.
    base::span<uint8_t> bytes = UNSAFE_BUFFERS(base::span<uint8_t>(out.data, out.size));
    value->emplace(bytes.begin(), bytes.end());
    for (uint8_t& byte : bytes) {
      volatile uint8_t& written = byte;
      written = 0;
    }
    free(out.data);
    return true;
  }

 private:
  void SetAbsent() {
    absent_ = true;
    state_ = SecretsState::kOk;
  }
  static int AddName(void* revisions, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    static_cast<std::map<std::string, std::string>*>(revisions)->emplace(
        std::string(reinterpret_cast<const char*>(key), key_len), std::string(reinterpret_cast<const char*>(value), std::min(value_len, kRevisionBytes)));
    return 0;
  }
  // The names are in the clear, so they are read without the key.
  bool ReadNames() {
    const crescent_store* table = store_.table();
    if (table->scan(table->user, kValueSpace, Bytes(""), 0, &File::AddName, &revisions_) != 0) return false;
    return std::ranges::all_of(revisions_, [](const auto& entry) { return config::IsSecretName(entry.first); });
  }

  const base::FilePath path_;
  SyncSqliteStore store_;
  std::map<std::string, std::string> revisions_;  // by name
  SecretsState state_ = SecretsState::kDamaged;
  bool open_ = false;
  bool absent_ = false;
  bool has_data_key_ = false;
};

// The sealing over an open file, for as long as one call needs it.
class Sealed {
 public:
  Sealed(File& file, SecretsStore::Key key) : store_(file.store().table(), crypto_.table(), std::move(key), std::vector<std::string>{kValueSpace}) {}
  Sealed(const Sealed&) = delete;
  Sealed& operator=(const Sealed&) = delete;
  const crescent_store* table() const { return store_.table(); }

 private:
  sync::providers::OpenSslCrypto crypto_;
  SyncSealedStore store_;
};

bool Commit(const crescent_store* table) {
  // Before, and under the lock: whoever reads after this gets what is written here, and whoever read before it is told to read again.
  NoteSecretsChange();
  if (!g_fail_commit && table->commit(table->user) == 0) return true;
  table->rollback(table->user);
  return false;
}

SecretWrite WriteResultOf(SecretsState state) {
  switch (state) {
    case SecretsState::kLocked:
      return SecretWrite::kLocked;
    case SecretsState::kNewer:
      return SecretWrite::kNewer;
    case SecretsState::kOk:
    case SecretsState::kDamaged:
      break;
  }
  return SecretWrite::kDamaged;
}

}  // namespace

SecretsListing::SecretsListing() = default;
SecretsListing::SecretsListing(const SecretsListing&) = default;
SecretsListing& SecretsListing::operator=(const SecretsListing&) = default;
SecretsListing::~SecretsListing() = default;
SecretsRead::SecretsRead() = default;
SecretsRead::SecretsRead(SecretsRead&&) = default;
SecretsRead& SecretsRead::operator=(SecretsRead&& other) {
  config::WipeSecrets(&values);
  state = other.state;
  missing = std::move(other.missing);
  values = std::move(other.values);
  return *this;
}
SecretsRead::~SecretsRead() { config::WipeSecrets(&values); }

std::string SecretsStateText(SecretsState state) {
  switch (state) {
    case SecretsState::kOk:
      break;
    case SecretsState::kLocked:
      return "Your secrets are locked: the system did not give Crescent its key. Nothing was changed.";
    case SecretsState::kDamaged:
      return "Your secrets cannot all be read: the file was changed or damaged, or this computer's key is another one now. Nothing was changed. Remove what does not work and "
             "add it again.";
    case SecretsState::kNewer:
      return "Your secrets were saved by a later version of Crescent. This version leaves them as they are.";
  }
  return std::string();
}

std::string SecretWriteText(SecretWrite result) {
  switch (result) {
    case SecretWrite::kDone:
      break;
    case SecretWrite::kBadName:
      return "A name has only A-Z, 0-9 and _, does not start with a digit, and is at most 64 long.";
    case SecretWrite::kBadValue:
      return "A value is one line of at most 4 KiB.";
    case SecretWrite::kExists:
      return "There is a secret with this name already. Replace it instead.";
    case SecretWrite::kNotSet:
      return "This secret is no longer there.";
    case SecretWrite::kChanged:
      return "It was changed meanwhile, so nothing was done. Look at it again.";
    case SecretWrite::kFull:
      return "At most " + std::to_string(config::kMaxSecrets) + " secrets are kept. Remove one first.";
    case SecretWrite::kLocked:
      return "Not saved: the system did not give Crescent the key that seals your secrets.";
    case SecretWrite::kDamaged:
      return "Not saved: the file of your secrets cannot be read or written.";
    case SecretWrite::kNewer:
      return SecretsStateText(SecretsState::kNewer);
  }
  return std::string();
}

SecretsStore::SecretsStore(base::FilePath data_folder) : data_folder_(std::move(data_folder)) {}
SecretsStore::~SecretsStore() = default;

// static
void SecretsStore::SetFailCommitForTesting(bool fail) { g_fail_commit = fail; }

base::FilePath SecretsStore::StorePath() const { return data_folder_.AppendASCII(kSecretsFolderName).AppendASCII(kSecretsFileName); }

SecretsListing SecretsStore::List(const Key& key) {
  const base::AutoLock lock(StoreLock());
  SecretsListing listing;
  File file(StorePath());
  listing.state = file.state();
  listing.revisions = file.revisions();
  for (const auto& [name, revision] : listing.revisions) listing.names.push_back(name);
  if (!file.ok()) return listing;
  if (!CanSeal(key)) {
    // With nothing kept there is nothing that cannot be read. What is added next says so if the key is still not there.
    if (!listing.names.empty()) listing.state = SecretsState::kLocked;
    return listing;
  }
  Sealed sealed(file, key);
  for (const std::string& name : listing.names) {
    std::optional<std::string> value;
    if (!File::Get(sealed.table(), kValueSpace, name, &value)) listing.state = SecretsState::kDamaged;
    if (value) config::WipeText(&*value);
  }
  return listing;
}

SecretsRead SecretsStore::Read(const std::vector<std::string>& names, const Key& key) {
  const base::AutoLock lock(StoreLock());
  SecretsRead read;
  File file(StorePath());
  read.state = file.state();
  if (!file.ok() && !file.absent()) return read;
  for (const std::string& name : names) {
    if (!file.revisions().contains(name)) read.missing.push_back(name);
  }
  if (!read.missing.empty() || names.empty()) return read;
  if (!CanSeal(key)) {
    read.state = SecretsState::kLocked;
    return read;
  }
  Sealed sealed(file, key);
  for (const std::string& name : names) {
    std::optional<std::string> value;
    if (!File::Get(sealed.table(), kValueSpace, name, &value) || !value) {
      read.state = SecretsState::kDamaged;
      config::WipeSecrets(&read.values);
      return read;
    }
    read.values.emplace_back(name, std::move(*value));
  }
  return read;
}

SecretWrite SecretsStore::Add(const std::string& name, const std::string& value, const Key& key) { return Put(name, value, nullptr, key); }
SecretWrite SecretsStore::Replace(const std::string& name, const std::string& value, const std::string& revision, const Key& key) { return Put(name, value, &revision, key); }

SecretWrite SecretsStore::Put(const std::string& name, const std::string& value, const std::string* revision, const Key& key) {
  if (!config::IsSecretName(name)) return SecretWrite::kBadName;
  if (!config::SecretValueProblem(value).empty()) return SecretWrite::kBadValue;
  const base::AutoLock lock(StoreLock());
  // Before the file is made: a store that cannot be written to is not left behind.
  if (!CanSeal(key)) return SecretWrite::kLocked;
  File file(StorePath());
  if (!file.ok() && !file.absent()) return WriteResultOf(file.state());
  const auto there = file.revisions().find(name);
  const bool is_there = there != file.revisions().end();
  if (revision) {
    if (!is_there) return SecretWrite::kNotSet;
    if (there->second != *revision) return SecretWrite::kChanged;
  } else {
    if (is_there) return SecretWrite::kExists;
    if (file.revisions().size() >= config::kMaxSecrets) return SecretWrite::kFull;
  }
  if (file.LostItsKey()) return SecretWrite::kDamaged;
  if (!file.OpenToWrite()) return SecretWrite::kDamaged;
  Sealed sealed(file, key);
  const crescent_store* table = sealed.table();
  if (table->begin(table->user) != 0) return SecretWrite::kDamaged;
  const std::string_view version_key = kVersionKey;
  const std::string_view version = kVersion;
  if (table->put(table->user, kAboutSpace, Bytes(version_key), version_key.size(), Bytes(version), version.size()) != 0 ||
      table->put(table->user, kValueSpace, Bytes(name), name.size(), Bytes(value), value.size()) != 0) {
    table->rollback(table->user);
    return SecretWrite::kDamaged;
  }
  return Commit(table) ? SecretWrite::kDone : SecretWrite::kDamaged;
}

SecretWrite SecretsStore::Remove(const std::string& name, const std::string& revision) {
  if (!config::IsSecretName(name)) return SecretWrite::kBadName;
  const base::AutoLock lock(StoreLock());
  File file(StorePath());
  if (file.absent()) return SecretWrite::kNotSet;
  if (!file.ok()) return WriteResultOf(file.state());
  const auto there = file.revisions().find(name);
  if (there == file.revisions().end()) return SecretWrite::kNotSet;
  if (there->second != revision) return SecretWrite::kChanged;
  if (!file.OpenToWrite()) return SecretWrite::kDamaged;
  const crescent_store* table = file.store().table();
  if (table->begin(table->user) != 0) return SecretWrite::kDamaged;
  const std::string_view data_key = SyncSealedStore::kKeyName;
  bool done = table->del(table->user, kValueSpace, Bytes(name), name.size()) == 0;
  if (file.revisions().size() == 1) done = done && table->del(table->user, SyncSealedStore::kKeySpace, Bytes(data_key), data_key.size()) == 0;
  if (!done) {
    table->rollback(table->user);
    return SecretWrite::kDamaged;
  }
  if (!Commit(table)) return SecretWrite::kDamaged;
  // So that what was sealed is not left in the log. If that does not work now, the next write takes it over.
  file.store().TruncateLog();
  return SecretWrite::kDone;
}

}  // namespace crescent
