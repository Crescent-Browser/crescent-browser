// Copyright 2026 Crescent Authors. MIT License.
// A crescent_store (native/core/sync/crescent_sync.h) that seals the values of chosen spaces on their way to another store and opens them on the way back. The vault
// keys, the pending Recovery Kit and the device key sit in spaces like these; the replicated tree and the Hub's journal (ciphertext and public keys) are not secret in the
// way a key is, and stay readable by SQLite tools.
//
// Envelope: a random 256-bit data key protects the values with AES-256-GCM (through the core's crypto table), each value bound to its space and key as authenticated
// data, so a changed value, a value moved to another key and a truncated value are refused. The data key itself is stored in the inner store sealed by OSCrypt
// (os_crypt_async, whose key the operating system protects: the Keychain on macOS). Integrity therefore never depends on OSCrypt's cipher mode (on macOS it is
// AES-128-CBC, which authenticates nothing): tampering with the stored data key only makes every value fail to open.
//
// A value that cannot be opened is a failed read, never an empty one: the core sees a storage error and the host decides, instead of the vault being quietly started
// over. A secret that cannot be sealed (the OS refuses the data key) is never written. A sealed value is: 0x02, a 12-byte nonce, the ciphertext and its 16-byte tag.
// Not thread-safe, like the stores it wraps.
#ifndef CRESCENT_SYNC_SEALED_STORE_H_
#define CRESCENT_SYNC_SEALED_STORE_H_

#include <stdint.h>

#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include <native/core/sync/crescent_sync.h>

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {

class SyncSealedStore {
 public:
  // The space and key under which the sealed data key is kept in the inner store.
  static constexpr char kKeySpace[] = "host.dek";
  static constexpr char kKeyName[] = "v1";

  // `inner`, `crypto` and what they point to outlive this object.
  SyncSealedStore(const crescent_store* inner,
                  const crescent_crypto* crypto,
                  scoped_refptr<const os_crypt_async::Encryptor> encryptor,
                  std::vector<std::string> sealed_spaces);
  SyncSealedStore(const SyncSealedStore&) = delete;
  SyncSealedStore& operator=(const SyncSealedStore&) = delete;
  ~SyncSealedStore();

  const crescent_store* table() const { return &table_; }
  bool IsSealed(const std::string& space) const { return sealed_.count(space) != 0; }
  // For sealed spaces that were not always sealed: seals what an earlier build wrote in them in the clear (the core's JSON objects), in one transaction, once for each
  // space (marked in "host.sealed"). From then on a value there that is not sealed is refused, as in the others. False: nothing was changed. Not inside a transaction.
  bool SealExisting(const std::vector<std::string>& spaces);

 private:
  struct Callbacks;

  // The data key, read from the inner store or (when `create`) made and stored in the open transaction. False: it cannot be had.
  bool DataKey(bool create);
  bool Seal(const std::string& space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len, std::vector<uint8_t>* sealed);
  bool Open(const std::string& space, const uint8_t* key, size_t key_len, const uint8_t* stored, size_t stored_len, std::vector<uint8_t>* value);

  const raw_ptr<const crescent_store> inner_;
  const raw_ptr<const crescent_crypto> crypto_;
  scoped_refptr<const os_crypt_async::Encryptor> encryptor_;
  std::set<std::string> sealed_;
  std::vector<uint8_t> data_key_;  // empty until needed
  bool data_key_uncommitted_ = false;  // made in the open transaction: forgotten if that rolls back
  crescent_store table_;
};

}  // namespace crescent

#endif  // CRESCENT_SYNC_SEALED_STORE_H_
