// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_sealed_store.h"

#include <stdlib.h>

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

#include "base/check.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "components/os_crypt/async/common/encryptor.h"

namespace crescent {
namespace {

constexpr uint8_t kDataKeyVersion = 0x01;  // the sealed data key: this byte, then what OSCrypt returned
constexpr uint8_t kValueVersion = 0x02;    // a sealed value
constexpr size_t kDataKeySize = 32;
constexpr size_t kNonceSize = 12;
constexpr size_t kTagSize = 16;
constexpr char kAadLabel[] = "crescent.sealed.v2";
constexpr char kMigratedSpace[] = "host.sealed";  // a row for each space SealExisting has been through, under the space's name

struct Row {
  std::vector<uint8_t> key, value;
};
// Keeps the rows still in the clear. The core writes these spaces as JSON objects; a sealed value starts with its version byte, and anything else is left to be refused.
int KeepClearRows(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
  if (value_len) {
    const base::span<const uint8_t> k = UNSAFE_BUFFERS(base::span<const uint8_t>(key, key_len));
    const base::span<const uint8_t> v = UNSAFE_BUFFERS(base::span<const uint8_t>(value, value_len));
    if (v[0] == '{') {
      static_cast<std::vector<Row>*>(ctx)->push_back({std::vector<uint8_t>(k.begin(), k.end()), std::vector<uint8_t>(v.begin(), v.end())});
    }
  }
  return 0;
}

// What a value is bound to: where it is stored.
std::vector<uint8_t> Aad(const std::string& space, const uint8_t* key, size_t key_len) {
  const std::string_view label(kAadLabel);
  std::vector<uint8_t> aad(label.begin(), label.end());
  aad.push_back(0);
  aad.insert(aad.end(), space.begin(), space.end());
  aad.push_back(0);
  if (key_len) {
    const base::span<const uint8_t> bytes = UNSAFE_BUFFERS(base::span<const uint8_t>(key, key_len));
    aad.insert(aad.end(), bytes.begin(), bytes.end());
  }
  return aad;
}

}  // namespace

struct SyncSealedStore::Callbacks {
  static SyncSealedStore* Self(void* user) { return static_cast<SyncSealedStore*>(user); }
  static const crescent_store* Inner(void* user) { return Self(user)->inner_; }

  static int Begin(void* user) { return Inner(user)->begin(Inner(user)->user); }
  static int Commit(void* user) {
    SyncSealedStore* self = Self(user);
    const int rv = self->inner_->commit(self->inner_->user);
    if (rv != 0 && self->data_key_uncommitted_) {
      self->data_key_.clear();  // the key that was made in this transaction was not stored
    }
    self->data_key_uncommitted_ = false;
    return rv;
  }
  static int Rollback(void* user) {
    SyncSealedStore* self = Self(user);
    if (self->data_key_uncommitted_) {
      self->data_key_.clear();
      self->data_key_uncommitted_ = false;
    }
    return self->inner_->rollback(self->inner_->user);
  }
  static int Del(void* user, const char* space, const uint8_t* key, size_t key_len) { return Inner(user)->del(Inner(user)->user, space, key, key_len); }

  static int Put(void* user, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    SyncSealedStore* self = Self(user);
    if (!self->IsSealed(space)) {
      return self->inner_->put(self->inner_->user, space, key, key_len, value, value_len);
    }
    std::vector<uint8_t> sealed;
    if (!self->Seal(space, key, key_len, value, value_len, &sealed)) {
      return 1;  // never store a secret that could not be sealed
    }
    return self->inner_->put(self->inner_->user, space, key, key_len, sealed.data(), sealed.size());
  }

  static int Get(void* user, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out) {
    SyncSealedStore* self = Self(user);
    if (!self->IsSealed(space)) {
      return self->inner_->get(self->inner_->user, space, key, key_len, out);
    }
    crescent_buffer stored = {};
    if (self->inner_->get(self->inner_->user, space, key, key_len, &stored) != 0) {
      return 1;
    }
    out->data = nullptr;
    out->size = 0;
    if (!stored.data) {
      return 0;  // absent
    }
    // `stored` is the inner store's (malloc'd); the plaintext handed out is ours, malloc'd with a trailing NUL, as crescent_store says.
    std::vector<uint8_t> plain;
    const bool opened = self->Open(space, key, key_len, stored.data, stored.size, &plain);
    free(stored.data);
    if (!opened) {
      return 1;
    }
    uint8_t* copy = static_cast<uint8_t*>(malloc(plain.size() + 1));
    if (!copy) {
      return 1;
    }
    base::span<uint8_t> to = UNSAFE_BUFFERS(base::span<uint8_t>(copy, plain.size() + 1));
    to.first(plain.size()).copy_from(plain);
    to[plain.size()] = 0;
    out->data = copy;
    out->size = plain.size();
    return 0;
  }

  struct ScanState {
    raw_ptr<SyncSealedStore> self;
    std::string space;
    crescent_scan_fn fn;
    RAW_PTR_EXCLUSION void* ctx;  // the visitor's own context, from the C interface
  };
  static int ScanOpened(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
    ScanState* state = static_cast<ScanState*>(ctx);
    std::vector<uint8_t> plain;
    if (!state->self->Open(state->space, key, key_len, value, value_len, &plain)) {
      return 1;  // a value that cannot be opened ends the scan, and the scan reports failure
    }
    return state->fn(state->ctx, key, key_len, plain.data(), plain.size());
  }
  static int Scan(void* user, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx) {
    SyncSealedStore* self = Self(user);
    if (!self->IsSealed(space)) {
      return self->inner_->scan(self->inner_->user, space, prefix, prefix_len, fn, ctx);
    }
    ScanState state{self, space, fn, ctx};
    return self->inner_->scan(self->inner_->user, space, prefix, prefix_len, &ScanOpened, &state);
  }
};

SyncSealedStore::SyncSealedStore(const crescent_store* inner,
                                 const crescent_crypto* crypto,
                                 scoped_refptr<const os_crypt_async::Encryptor> encryptor,
                                 std::vector<std::string> sealed_spaces)
    : inner_(inner), crypto_(crypto), encryptor_(std::move(encryptor)), sealed_(sealed_spaces.begin(), sealed_spaces.end()) {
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

SyncSealedStore::~SyncSealedStore() {
  std::fill(data_key_.begin(), data_key_.end(), uint8_t{0});
}

bool SyncSealedStore::SealExisting(const std::vector<std::string>& spaces) {
  if (table_.begin(table_.user) != 0) {
    return false;
  }
  bool ok = true;
  for (const std::string& space : spaces) {
    CHECK(IsSealed(space));
    const uint8_t* name = reinterpret_cast<const uint8_t*>(space.data());
    crescent_buffer done = {};
    if (inner_->get(inner_->user, kMigratedSpace, name, space.size(), &done) != 0) {
      ok = false;
      break;
    }
    if (done.data) {
      free(done.data);
      continue;
    }
    std::vector<Row> rows;  // read before any is written
    ok = inner_->scan(inner_->user, space.c_str(), reinterpret_cast<const uint8_t*>(""), 0, &KeepClearRows, &rows) == 0;
    for (const Row& row : rows) {
      ok = ok && table_.put(table_.user, space.c_str(), row.key.data(), row.key.size(), row.value.data(), row.value.size()) == 0;
    }
    const uint8_t mark = '1';
    ok = ok && inner_->put(inner_->user, kMigratedSpace, name, space.size(), &mark, 1) == 0;
    if (!ok) {
      break;
    }
  }
  if (!ok || table_.commit(table_.user) != 0) {
    table_.rollback(table_.user);
    return false;
  }
  return true;
}

bool SyncSealedStore::DataKey(bool create) {
  if (data_key_.size() == kDataKeySize) {
    return true;
  }
  const uint8_t* name = reinterpret_cast<const uint8_t*>(kKeyName);
  crescent_buffer stored = {};
  if (inner_->get(inner_->user, kKeySpace, name, sizeof(kKeyName) - 1, &stored) != 0) {
    return false;
  }
  if (stored.data) {
    std::optional<std::string> key;
    if (stored.size > 1 && stored.data[0] == kDataKeyVersion && encryptor_->IsDecryptionAvailable()) {
      key = encryptor_->DecryptData(UNSAFE_BUFFERS(base::span<const uint8_t>(stored.data, stored.size)).subspan(1u));
    }
    free(stored.data);
    if (!key || key->size() != kDataKeySize) {
      return false;  // the OS key changed or is locked, or the stored key was altered
    }
    data_key_.assign(key->begin(), key->end());
    return true;
  }
  if (!create || !encryptor_->IsEncryptionAvailable()) {
    return false;
  }
  std::vector<uint8_t> fresh(kDataKeySize);
  if (crypto_->random_bytes(crypto_->user, fresh.data(), fresh.size()) != 0) {
    return false;
  }
  const std::optional<std::vector<uint8_t>> sealed = encryptor_->EncryptString(std::string(fresh.begin(), fresh.end()));
  if (!sealed || sealed->empty()) {
    return false;
  }
  std::vector<uint8_t> row;
  row.push_back(kDataKeyVersion);
  row.insert(row.end(), sealed->begin(), sealed->end());
  if (inner_->put(inner_->user, kKeySpace, name, sizeof(kKeyName) - 1, row.data(), row.size()) != 0) {
    return false;
  }
  data_key_ = std::move(fresh);
  data_key_uncommitted_ = true;
  return true;
}

bool SyncSealedStore::Seal(const std::string& space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len, std::vector<uint8_t>* sealed) {
  if (!DataKey(/*create=*/true)) {
    return false;
  }
  uint8_t nonce[kNonceSize];
  if (crypto_->random_bytes(crypto_->user, nonce, sizeof(nonce)) != 0) {
    return false;
  }
  const std::vector<uint8_t> aad = Aad(space, key, key_len);
  sealed->assign(1 + kNonceSize + value_len + kTagSize, 0);
  (*sealed)[0] = kValueVersion;
  base::span<uint8_t> out(*sealed);
  out.subspan(1u, kNonceSize).copy_from(nonce);
  return crypto_->aead_seal(crypto_->user, data_key_.data(), data_key_.size(), nonce, aad.data(), aad.size(), value, value_len, out.subspan(1u + kNonceSize).data()) == 0;
}

bool SyncSealedStore::Open(const std::string& space, const uint8_t* key, size_t key_len, const uint8_t* stored, size_t stored_len, std::vector<uint8_t>* value) {
  if (stored_len < 1 + kNonceSize + kTagSize || stored[0] != kValueVersion || !DataKey(/*create=*/false)) {
    return false;
  }
  const base::span<const uint8_t> bytes = UNSAFE_BUFFERS(base::span<const uint8_t>(stored, stored_len));
  const size_t cipher_len = stored_len - 1 - kNonceSize;
  const std::vector<uint8_t> aad = Aad(space, key, key_len);
  value->assign(cipher_len - kTagSize, 0);
  return crypto_->aead_open(crypto_->user, data_key_.data(), data_key_.size(), bytes.subspan(1u, kNonceSize).data(), aad.data(), aad.size(),
                            bytes.subspan(1u + kNonceSize).data(), cipher_len, value->data()) == 0;
}

}  // namespace crescent
