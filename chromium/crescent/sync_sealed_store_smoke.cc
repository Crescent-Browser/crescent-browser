// Copyright 2026 Crescent Authors. MIT License.
// SyncSealedStore: sealed spaces are sealed at rest and opened on the way back, other spaces pass through untouched, a value that cannot be opened is a failed read and
// never an empty one, and a secret that cannot be sealed is never written. Synthetic keys (the test encryptor's, random per instance).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/files/file_path.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/keychain_test_encryptors.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/providers/openssl_crypto.h>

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

struct Read {
  int rv = -1;
  bool present = false;
  std::string value;
};
Read Get(const crescent_store* t, const char* space, const std::string& key) {
  Read read;
  crescent_buffer out = {};
  read.rv = t->get(t->user, space, B(key), key.size(), &out);
  read.present = out.data != nullptr;
  if (out.data) {
    read.value = std::string(reinterpret_cast<const char*>(out.data), out.size);
    Check(UNSAFE_BUFFERS(out.data[out.size]) == 0, "get: the copy ends with a NUL");
    free(out.data);
  }
  return read;
}

bool Commit(const crescent_store* t, const char* space, const std::string& key, const std::string& value) {
  if (t->begin(t->user) != 0) {
    return false;
  }
  if (Put(t, space, key, value) != 0 || t->commit(t->user) != 0) {
    t->rollback(t->user);
    return false;
  }
  return true;
}

struct Rows {
  std::vector<std::pair<std::string, std::string>> rows;
  size_t stop_after = SIZE_MAX;
};
int Collect(void* ctx, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
  Rows* rows = static_cast<Rows*>(ctx);
  rows->rows.emplace_back(std::string(reinterpret_cast<const char*>(key), key_len), std::string(reinterpret_cast<const char*>(value), value_len));
  return rows->rows.size() >= rows->stop_after ? 1 : 0;
}

struct Fixture {
  crescent::sync::providers::OpenSslCrypto crypto;
  crescent::SyncSqliteStore file;
  scoped_refptr<os_crypt_async::TestEncryptor> encryptor = os_crypt_async::GetTestEncryptorForTesting();
  std::unique_ptr<crescent::SyncSealedStore> sealed;
  Fixture() {
    Check(file.Open(base::FilePath()), "an in-memory store opens");
    sealed = Another(encryptor);
  }
  // A second store over the same file, as a restart makes.
  std::unique_ptr<crescent::SyncSealedStore> Another(scoped_refptr<const os_crypt_async::Encryptor> with) {
    return std::make_unique<crescent::SyncSealedStore>(file.table(), crypto.table(), std::move(with), std::vector<std::string>{"secret", "secret2"});
  }
};

void SealedAtRest() {
  Fixture f;
  const crescent_store* t = f.sealed->table();
  const crescent_store* raw = f.file.table();
  const std::string key32 = "VGhpcyBpcyBhIHZhdWx0IGtleSBvZiAzMiBieXRlcyE=";  // what the core stores: a vault key in base64
  Check(t->struct_size == sizeof(crescent_store) && t->begin && t->commit && t->rollback && t->put && t->get && t->del && t->scan, "the table is complete");
  Check(f.sealed->IsSealed("secret") && f.sealed->IsSealed("secret2") && !f.sealed->IsSealed("open"), "which spaces are sealed");
  Check(!Get(raw, "host.dek", "v1").present, "no data key exists before the first secret");
  Check(Put(t, "secret", "k", key32) != 0, "a put outside a transaction is refused (the inner store's rule)");
  Check(Commit(t, "secret", "epoch1", key32) && Commit(t, "open", "epoch1", key32), "a sealed and an unsealed write");

  const Read sealed_raw = Get(raw, "secret", "epoch1");
  Check(sealed_raw.present && sealed_raw.value.find(key32) == std::string::npos && sealed_raw.value.size() > key32.size(), "what is on disk for a sealed value is not the value");
  Check(!sealed_raw.value.empty() && static_cast<uint8_t>(sealed_raw.value[0]) == 0x02 && sealed_raw.value.size() == 1 + 12 + key32.size() + 16, "it is the version byte, a nonce, the ciphertext and a tag");
  const Read data_key = Get(raw, "host.dek", "v1");
  Check(data_key.present && static_cast<uint8_t>(data_key.value[0]) == 0x01 && data_key.value.size() > 33, "the data key is stored, sealed by the operating system");
  Check(Get(raw, "open", "epoch1").value == key32, "an unsealed space is stored as it is");
  const Read opened = Get(t, "secret", "epoch1");
  Check(opened.rv == 0 && opened.value == key32, "a sealed value reads back as written");
  Check(Get(t, "open", "epoch1").value == key32, "and an unsealed one");
  const Read absent = Get(t, "secret", "nothing");
  Check(absent.rv == 0 && !absent.present, "an absent sealed key is absent, not an error");

  Check(Commit(t, "secret", "empty", ""), "an empty value");
  const Read empty = Get(t, "secret", "empty");
  Check(empty.rv == 0 && empty.present && empty.value.empty(), "reads back as present and empty");
  const std::string binary("a\0b\xff", 4);
  Check(Commit(t, "secret", std::string("k\0", 2), binary) && Get(t, "secret", std::string("k\0", 2)).value == binary, "binary keys and values");

  // rollback and delete go through
  Check(t->begin(t->user) == 0 && Put(t, "secret", "gone", "x") == 0 && t->rollback(t->user) == 0 && !Get(t, "secret", "gone").present, "a rolled back sealed write is gone");
  Check(t->begin(t->user) == 0 && t->del(t->user, "secret", B("epoch1"), 6) == 0 && t->commit(t->user) == 0 && !Get(t, "secret", "epoch1").present, "delete");

  // scans
  Check(Commit(t, "secret", "e/1", "one") && Commit(t, "secret", "e/2", "two") && Commit(t, "secret", "f/1", "other"), "seed a scan");
  Rows rows;
  Check(t->scan(t->user, "secret", B("e/"), 2, &Collect, &rows) == 0 && rows.rows.size() == 2 && rows.rows[0] == std::make_pair(std::string("e/1"), std::string("one")) &&
            rows.rows[1].second == "two",
        "a scan of a sealed space returns the plain values, ascending");
  Rows stopped;
  stopped.stop_after = 1;
  Check(t->scan(t->user, "secret", B("e/"), 2, &Collect, &stopped) != 0 && stopped.rows.size() == 1, "a visitor can stop the scan");
  Rows open_rows;
  Check(t->scan(t->user, "open", B(""), 0, &Collect, &open_rows) == 0 && open_rows.rows.size() == 1, "an unsealed space scans as before");
}

void WhatCannotBeOpened() {
  Fixture f;
  const crescent_store* t = f.sealed->table();
  const crescent_store* raw = f.file.table();
  Check(Commit(t, "secret", "k", "the vault key") && Commit(t, "secret", "k2", "another vault key"), "write");
  const std::string good = Get(raw, "secret", "k").value;

  // Every kind of change to a stored value is a failed read: a plaintext planted in the space, another version, a cut, an extension, and a flip of each single byte
  // (the version, the nonce, the ciphertext, the tag).
  Check(Commit(raw, "secret", "plain", "not sealed at all") && Get(t, "secret", "plain").rv != 0, "a plaintext planted in a sealed space is refused: sealing is never silently skipped");
  std::string future = good;
  future[0] = 0x01;
  Check(Commit(raw, "secret", "old", future) && Get(t, "secret", "old").rv != 0, "another version");
  Check(Commit(raw, "secret", "short", good.substr(0, 2)) && Get(t, "secret", "short").rv != 0, "a version byte and one more");
  Check(Commit(raw, "secret", "cut", good.substr(0, good.size() - 1)) && Get(t, "secret", "cut").rv != 0, "a value one byte short");
  Check(Commit(raw, "secret", "long", good + "x") && Get(t, "secret", "long").rv != 0, "a value one byte long");
  Check(Commit(raw, "secret", "nothing-stored", "") && Get(t, "secret", "nothing-stored").rv != 0, "an empty stored value is not a sealed value");
  int flips_refused = 0;
  for (size_t i = 0; i < good.size(); ++i) {
    std::string flipped = good;
    flipped[i] ^= 0x01;
    Check(Commit(raw, "secret", "flip", flipped), "plant a flipped value");
    if (Get(t, "secret", "flip").rv != 0) {
      ++flips_refused;
    }
  }
  Check(flips_refused == static_cast<int>(good.size()), "a flip of any one byte of a sealed value is refused (" + std::to_string(flips_refused) + " of " + std::to_string(good.size()) + ")");

  // A value is bound to where it is stored.
  Check(Commit(raw, "secret", "moved", good) && Get(t, "secret", "moved").rv != 0, "a sealed value copied to another key does not open there");
  Check(Commit(raw, "secret2", "k", good) && Get(t, "secret2", "k").rv != 0, "nor in another space");

  Rows rows;
  Check(t->scan(t->user, "secret", B(""), 0, &Collect, &rows) != 0, "a scan that meets a value it cannot open fails");

  // The data key: an OS key that changed, one that is gone, and a stored key that was altered.
  auto other = f.Another(os_crypt_async::GetTestEncryptorForTesting());
  Check(Get(other->table(), "secret", "k").rv != 0, "another OS key cannot open the data key, so no value opens");
  Check(Commit(other->table(), "secret", "new", "x") == false, "and nothing new is sealed under it either");
  auto none = f.Another(os_crypt_async::GetTestEncryptorWithoutKeysForTesting());
  Check(Get(none->table(), "secret", "k").rv != 0, "an OS with no key cannot open them");
  Check(Get(f.Another(f.encryptor)->table(), "secret", "k").value == "the vault key", "the right OS key still reads them, from a fresh store over the same file");
  const std::string dek = Get(raw, "host.dek", "v1").value;
  for (size_t i : {size_t{0}, size_t{1}, dek.size() / 2, dek.size() - 1}) {
    std::string altered = dek;
    altered[i] ^= 0x10;
    Check(Commit(raw, "host.dek", "v1", altered), "alter the stored data key");
    Check(Get(f.Another(f.encryptor)->table(), "secret", "k").rv != 0, "an altered data key opens nothing (byte " + std::to_string(i) + ")");
  }
  Check(Commit(raw, "host.dek", "v1", dek) && Get(f.Another(f.encryptor)->table(), "secret", "k").value == "the vault key", "and the original data key restores them");
  Check(raw->begin(raw->user) == 0 && raw->del(raw->user, "host.dek", B("v1"), 2) == 0 && raw->commit(raw->user) == 0, "delete the data key");
  Check(Get(f.Another(f.encryptor)->table(), "secret", "k").rv != 0, "values without their data key are a failed read, not an empty one");
}

void TheDataKeyFollowsTheTransaction() {
  Fixture f;
  const crescent_store* t = f.sealed->table();
  const crescent_store* raw = f.file.table();
  Check(t->begin(t->user) == 0 && Put(t, "secret", "a", "first") == 0, "the first secret makes the data key in the open transaction");
  Check(Get(raw, "host.dek", "v1").present, "(it is in the transaction)");
  Check(t->rollback(t->user) == 0 && !Get(raw, "host.dek", "v1").present && !Get(raw, "secret", "a").present, "a rollback takes the data key back with the value");
  Check(Commit(t, "secret", "b", "second"), "the next secret makes a data key again, and commits");
  Check(Get(f.Another(f.encryptor)->table(), "secret", "b").value == "second", "and a later start can open it (the key that was forgotten was not used)");
  Check(Commit(t, "secret", "c", "third") && Get(f.Another(f.encryptor)->table(), "secret", "c").value == "third", "later secrets use the same key");
}

void WhatCannotBeSealed() {
  Fixture f;
  auto none = f.Another(os_crypt_async::GetTestEncryptorWithoutKeysForTesting());
  const crescent_store* t = none->table();
  Check(t->begin(t->user) == 0, "begin");
  Check(Put(t, "secret", "k", "must not be stored in the clear") != 0, "a secret is refused when the OS cannot seal it");
  Check(Put(t, "open", "k", "fine") == 0, "an unsealed space is still written");
  Check(t->commit(t->user) == 0, "commit");
  Check(!Get(f.file.table(), "secret", "k").present && Get(f.file.table(), "open", "k").value == "fine", "nothing of the secret reached the file");
  Check(!Get(f.file.table(), "host.dek", "v1").present, "and no data key was made that nothing protects");
}

// A space that joins the sealed ones: what was written there in the clear is sealed once, whole or not at all.
void ASpaceThatJoins() {
  Fixture f;
  const crescent_store* raw = f.file.table();
  const std::string tree = "{\"v\":2,\"nodes\":[]}", queued = "{\"command\":{}}";
  Check(Commit(raw, "secret", "confirmed", tree) && Commit(raw, "secret2", "01", queued) && Commit(raw, "secret2", "odd", "not the core's JSON"), "an earlier build's rows");
  {
    auto none = f.Another(os_crypt_async::GetTestEncryptorWithoutKeysForTesting());
    Check(!none->SealExisting({"secret", "secret2"}), "with no OS key nothing is sealed");
    Check(Get(raw, "secret", "confirmed").value == tree && Get(raw, "secret2", "01").value == queued && !Get(raw, "host.sealed", "secret").present && !Get(raw, "host.dek", "v1").present,
          "and nothing is changed");
  }
  Check(f.sealed->SealExisting({"secret", "secret2"}), "sealed");
  const crescent_store* t = f.sealed->table();
  Check(static_cast<uint8_t>(Get(raw, "secret", "confirmed").value[0]) == 0x02 && static_cast<uint8_t>(Get(raw, "secret2", "01").value[0]) == 0x02, "the rows are sealed on disk");
  Check(Get(t, "secret", "confirmed").value == tree && Get(t, "secret2", "01").value == queued, "and read back as they were");
  Check(Get(raw, "secret2", "odd").value == "not the core's JSON" && Get(t, "secret2", "odd").rv != 0, "what the core did not write is left, and refused");
  Check(Get(raw, "host.sealed", "secret").present && Get(raw, "host.sealed", "secret2").present, "each space is marked");
  const std::string sealed_row = Get(raw, "secret", "confirmed").value;
  Check(f.Another(f.encryptor)->SealExisting({"secret", "secret2"}) && Get(raw, "secret", "confirmed").value == sealed_row, "a later start changes nothing");
  Check(Commit(raw, "secret", "confirmed", tree), "a value in the clear planted afterwards");
  Check(f.Another(f.encryptor)->SealExisting({"secret"}) && Get(raw, "secret", "confirmed").value == tree && Get(t, "secret", "confirmed").rv != 0, "is not adopted: it is refused");
  Fixture empty;
  Check(empty.sealed->SealExisting({"secret"}) && Get(empty.file.table(), "host.sealed", "secret").present && !Get(empty.file.table(), "host.dek", "v1").present,
        "a new store is only marked: no data key is made for nothing");
}

// The Keychain that refuses and then allows (what Try again makes happen on a Mac whose prompt was closed). A refused Keychain is not an empty one: Chromium keeps its provider in the key
// ring with no key, so the data key row can be seen but not opened, and nothing can be sealed. Each start is a new store over the same file, as a restart or a second try makes.
void AKeychainThatRefusesThenAllows() {
  using crescent::keychain_testing::AllowedEncryptor;
  using crescent::keychain_testing::RefusedEncryptor;
  Fixture f;
  const crescent_store* raw = f.file.table();
  for (int attempt = 1; attempt <= 3; ++attempt) {
    auto refused = f.Another(RefusedEncryptor());
    Check(!Commit(refused->table(), "secret", "k", "must not be stored in the clear"), "try " + std::to_string(attempt) + ": a secret is refused when the Keychain refused");
    Check(Commit(refused->table(), "open", "k", "fine") && Get(raw, "open", "k").value == "fine", "an unsealed space is still written");
    Check(!Get(raw, "secret", "k").present && !Get(raw, "host.dek", "v1").present, "and no secret and no data key reached the file");
  }
  auto allowed = f.Another(AllowedEncryptor());
  Check(Commit(allowed->table(), "secret", "k", "the vault key"), "the next try, with the Keychain allowed, seals it");
  const std::string dek = Get(raw, "host.dek", "v1").value, value = Get(raw, "secret", "k").value;
  Check(!dek.empty() && !value.empty() && static_cast<uint8_t>(value[0]) == 0x02, "sealed on disk");

  // Refused again, on a later start: what is stored is a failed read, never an empty one, and nothing is replaced or added.
  for (int attempt = 1; attempt <= 3; ++attempt) {
    auto refused = f.Another(RefusedEncryptor());
    const Read read = Get(refused->table(), "secret", "k");
    Check(read.rv != 0 && !read.present, "try " + std::to_string(attempt) + " after: a failed read, not an empty one");
    Check(!Commit(refused->table(), "secret", "k", "another key") && !Commit(refused->table(), "secret", "k2", "x"), "nothing is written over it, nothing new is sealed");
    Rows rows;
    Check(refused->table()->scan(refused->table()->user, "secret", B(""), 0, &Collect, &rows) != 0, "a scan fails rather than shows nothing");
  }
  Check(Get(raw, "host.dek", "v1").value == dek && Get(raw, "secret", "k").value == value, "the data key and the value are byte for byte what they were");
  auto another_keychain = f.Another(AllowedEncryptor("other"));
  Check(Get(another_keychain->table(), "secret", "k").rv != 0 && !Commit(another_keychain->table(), "secret", "k2", "x") && Get(raw, "host.dek", "v1").value == dek,
        "another Keychain's key cannot open them either, and replaces nothing");
  Check(Get(f.Another(AllowedEncryptor())->table(), "secret", "k").value == "the vault key", "the Keychain that allowed it before opens it, from a new ask");

  // Rows an earlier build left in the clear are sealed only once the Keychain allows, whole or not at all.
  Fixture earlier;
  const crescent_store* old_rows = earlier.file.table();
  const std::string tree = "{\"v\":2,\"nodes\":[]}";
  Check(Commit(old_rows, "secret", "confirmed", tree), "a row from an earlier build");
  {
    auto refused = earlier.Another(RefusedEncryptor());
    Check(!refused->SealExisting({"secret"}) && Get(old_rows, "secret", "confirmed").value == tree && !Get(old_rows, "host.sealed", "secret").present && !Get(old_rows, "host.dek", "v1").present,
          "with the Keychain refused nothing is sealed and nothing is changed");
  }
  auto allowed_later = earlier.Another(AllowedEncryptor());
  Check(allowed_later->SealExisting({"secret"}) && Get(allowed_later->table(), "secret", "confirmed").value == tree && static_cast<uint8_t>(Get(old_rows, "secret", "confirmed").value[0]) == 0x02,
        "and it is sealed at the next try that is allowed");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  SealedAtRest();
  WhatCannotBeOpened();
  TheDataKeyFollowsTheTransaction();
  WhatCannotBeSealed();
  ASpaceThatJoins();
  AKeychainThatRefusesThenAllows();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
