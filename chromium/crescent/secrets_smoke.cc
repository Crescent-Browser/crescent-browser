// Copyright 2026 Crescent Authors. MIT License.
// The person's secrets, kept (crescent/secrets_store.h) and handed out (crescent/secrets_service.h): real files in a temporary folder, Chromium's SQLite, and stand-ins for
// the key that the system's keychain gives or refuses. No keychain is touched.
//
//   * a store that is not there holds nothing and is not made by looking; add, replace and remove do only what the person saw; the limits;
//   * a key that cannot be had, a key that is another one, a damaged file, a file of a later version and a write that was cut short are answers of their own, and none
//     of them changes what is kept;
//   * looking changes no byte and leaves nothing beside the file, whatever the file is; and what a crash leaves behind, at any point of the first write, is read whole or
//     is a store with nothing in it;
//   * what the person confirms is done only to the secret they saw: not to one that was replaced, or removed and added again, meanwhile;
//   * no value is in any file of the folder;
//   * the service asks the person for the key only for what the person did, answers with every value or with none, and tells who listens.
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/keychain_test_encryptors.h"
#include "crescent/secret_source.h"
#include "crescent/secrets_service.h"
#include "crescent/secrets_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/config/secrets.h>
#include <native/core/sync/crescent_sync.h>

namespace {

using crescent::SecretAnswer;
using crescent::SecretsListing;
using crescent::SecretsRead;
using crescent::SecretsService;
using crescent::SecretsState;
using crescent::SecretsStore;
using crescent::SecretWrite;
using crescent::keychain_testing::AllowedEncryptor;
using crescent::keychain_testing::RefusedEncryptor;
namespace config = crescent::config;
using Names = std::vector<std::string>;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cerr << "FAIL " << what << "\n";
}

const uint8_t* Bytes(std::string_view text) { return reinterpret_cast<const uint8_t*>(text.data()); }

// Made up, and long enough that finding it in a file is no accident.
std::string ValueOf(const std::string& name) { return "made-up value of " + name + " \xc3\xa9 $(x) {secret:" + name + "}"; }

struct Folder {
  base::ScopedTempDir temp;
  Folder() { Check(temp.CreateUniqueTempDir(), "a temporary folder"); }
  SecretsStore Store() const { return SecretsStore(temp.GetPath()); }
  base::FilePath Secrets() const { return temp.GetPath().AppendASCII(crescent::kSecretsFolderName); }
  // Every byte of every file in it.
  std::string Everything() const {
    std::string all;
    base::FileEnumerator files(temp.GetPath(), /*recursive=*/true, base::FileEnumerator::FILES);
    for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
      std::string text;
      Check(base::ReadFileToString(path, &text), "a file is read");
      all += text;
    }
    return all;
  }
  // The files beside each other in the secrets' folder, by name, each with its bytes.
  std::map<std::string, std::string> Files() const {
    std::map<std::string, std::string> all;
    base::FileEnumerator files(Secrets(), /*recursive=*/false, base::FileEnumerator::FILES);
    for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) Check(base::ReadFileToString(path, &all[path.BaseName().value()]), "a file is read");
    return all;
  }
  // The file of the secrets, with these bytes, as something else left it.
  void Leave(std::string_view bytes) const { Check(base::CreateDirectory(Secrets()) && base::WriteFile(Store().StorePath(), bytes), "a file is left there"); }
  // What a listing says of the secret, for Replace and Remove. It needs no key.
  std::string Revision(const std::string& name) const {
    const SecretsListing listing = Store().List(nullptr);
    const auto found = listing.revisions.find(name);
    return found == listing.revisions.end() ? std::string() : found->second;
  }
  // Writes a row under the store's back, as something else would.
  void Plant(const char* space, std::string_view key, std::string_view value) const {
    crescent::SyncSqliteStore file;
    Check(file.Open(Store().StorePath()), "the file opens");
    const crescent_store* table = file.table();
    Check(table->begin(table->user) == 0 && table->put(table->user, space, Bytes(key), key.size(), Bytes(value), value.size()) == 0 && table->commit(table->user) == 0, "a row is planted");
    file.Close();
  }
  void Uproot(const char* space, std::string_view key) const {
    crescent::SyncSqliteStore file;
    Check(file.Open(Store().StorePath()), "the file opens");
    const crescent_store* table = file.table();
    Check(table->begin(table->user) == 0 && table->del(table->user, space, Bytes(key), key.size()) == 0 && table->commit(table->user) == 0, "a row is taken out");
    file.Close();
  }
};

// The value of one name, or nothing.
std::string Read(const Folder& folder, const std::string& name, const std::string& tag = "k1") {
  const SecretsRead read = folder.Store().Read({name}, AllowedEncryptor(tag));
  return read.state == SecretsState::kOk && read.missing.empty() && read.values.size() == 1 && read.values[0].first == name ? read.values[0].second : std::string();
}

void NothingIsMadeByLooking() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const SecretsListing listing = store.List(AllowedEncryptor());
  Check(listing.state == SecretsState::kOk && listing.names.empty(), "no file: no secrets");
  Check(store.List(RefusedEncryptor()).state == SecretsState::kOk, "and nothing that is locked");
  const SecretsRead read = store.Read({"A", "B"}, AllowedEncryptor());
  Check(read.state == SecretsState::kOk && read.missing == Names({"A", "B"}) && read.values.empty(), "they are not set");
  Check(store.Replace("A", "x", folder.Revision("A"), AllowedEncryptor()) == SecretWrite::kNotSet && store.Remove("A", folder.Revision("A")) == SecretWrite::kNotSet, "nothing to replace or remove");
  Check(store.Add("A", "x", RefusedEncryptor()) == SecretWrite::kLocked && store.Add("A", "x", nullptr) == SecretWrite::kLocked, "nothing is added without a key");
  Check(!base::PathExists(folder.Secrets()), "and nothing was made");
}

void AddReplaceRemove() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  Check(store.Add("B", ValueOf("B"), key) == SecretWrite::kDone && store.Add("A", ValueOf("A"), key) == SecretWrite::kDone, "added");
  int mode = 0;
  Check(base::GetPosixFilePermissions(folder.Secrets(), &mode) && mode == 0700, "the folder is the person's own");
  Check(base::GetPosixFilePermissions(store.StorePath(), &mode) && (mode & 077) == 0, "and the file");
  Check(store.List(key).names == Names({"A", "B"}) && store.List(key).state == SecretsState::kOk, "listed by name");
  Check(Read(folder, "A") == ValueOf("A") && Read(folder, "B") == ValueOf("B"), "each its own value, byte for byte");
  const SecretsRead both = store.Read({"B", "A"}, key);
  Check(both.values == config::SecretValues({{"B", ValueOf("B")}, {"A", ValueOf("A")}}), "in the order asked for");
  const SecretsRead some = store.Read({"A", "C"}, key);
  Check(some.missing == Names{"C"} && some.values.empty(), "one that is not set: none of them");
  Check(store.Read({}, key).values.empty(), "none asked for, none given");

  Check(store.Add("A", "other", key) == SecretWrite::kExists && Read(folder, "A") == ValueOf("A"), "add does not replace");
  Check(store.Replace("C", "other", folder.Revision("C"), key) == SecretWrite::kNotSet && store.List(key).names.size() == 2, "replace does not add");
  Check(store.Replace("A", "other", folder.Revision("A"), key) == SecretWrite::kDone && Read(folder, "A") == "other" && Read(folder, "B") == ValueOf("B"), "replaced, that one only");
  for (const char* name : {"", "a", "Ab", "1A", "A-B", "A B"}) Check(store.Add(name, "x", key) == SecretWrite::kBadName, std::string("no name: ") + name);
  for (const std::string& value : {std::string(), std::string("a\nb"), std::string("a\0b", 3), std::string(config::kMaxSecretValueBytes + 1, 'x')}) {
    Check(store.Add("D", value, key) == SecretWrite::kBadValue, "a value that cannot be one");
  }
  Check(store.Add("D", std::string(config::kMaxSecretValueBytes, 'x'), key) == SecretWrite::kDone, "4 KiB is one");
  Check(store.Remove("D", folder.Revision("D")) == SecretWrite::kDone && store.Remove("D", folder.Revision("D")) == SecretWrite::kNotSet && store.List(key).names == Names({"A", "B"}), "removed, once");

  const std::string bytes = folder.Everything();
  Check(bytes.find("made-up value") == std::string::npos && bytes.find("other") == std::string::npos, "no value is in the files");
  Check(bytes.find("secrets") != std::string::npos, "which were looked at");
}

void TheLimit() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  for (size_t i = 0; i < config::kMaxSecrets; ++i) Check(store.Add("N" + std::to_string(i), "x", key) == SecretWrite::kDone, "one of the hundred");
  Check(store.Add("MORE", "x", key) == SecretWrite::kFull, "not one more");
  Check(store.Replace("N0", "y", folder.Revision("N0"), key) == SecretWrite::kDone, "one of them can still be replaced");
  Check(store.Remove("N1", folder.Revision("N1")) == SecretWrite::kDone && store.Add("MORE", "x", key) == SecretWrite::kDone, "and makes room when it goes");
}

void AKeyThatCannotBeHad() {
  const Folder folder;
  SecretsStore store = folder.Store();
  Check(store.Add("A", ValueOf("A"), AllowedEncryptor()) == SecretWrite::kDone, "added");
  for (const SecretsStore::Key& none : {SecretsStore::Key(RefusedEncryptor()), SecretsStore::Key()}) {
    const SecretsListing listing = store.List(none);
    Check(listing.state == SecretsState::kLocked && listing.names == Names{"A"}, "locked, and the names are still known");
    const SecretsRead read = store.Read({"A"}, none);
    Check(read.state == SecretsState::kLocked && read.missing.empty() && read.values.empty(), "locked is not `not set`");
    Check(store.Read({"C"}, none).missing == Names{"C"}, "and what is not set is said without the key");
    Check(store.Add("B", "x", none) == SecretWrite::kLocked && store.Replace("A", "x", folder.Revision("A"), none) == SecretWrite::kLocked, "nothing is written");
  }
  Check(Read(folder, "A") == ValueOf("A"), "and with the key it is all there");

  // Another key: the keychain was reset, or the folder came from another computer.
  const auto other = AllowedEncryptor("k2");
  Check(store.List(other).state == SecretsState::kDamaged && store.List(other).names == Names{"A"}, "another key opens nothing");
  Check(store.Read({"A"}, other).state == SecretsState::kDamaged && store.Read({"A"}, other).values.empty(), "and gives nothing");
  Check(store.Add("B", "x", other) == SecretWrite::kDamaged && store.Replace("A", "x", folder.Revision("A"), other) == SecretWrite::kDamaged, "nothing is sealed over what the first key sealed");
  Check(Read(folder, "A") == ValueOf("A") && store.List(AllowedEncryptor()).names == Names{"A"}, "which is as it was");
  Check(store.Remove("A", folder.Revision("A")) == SecretWrite::kDone, "the person removes what does not open");
  Check(store.Add("A", "again", other) == SecretWrite::kDone && Read(folder, "A", "k2") == "again", "and adds it again, with the key there is now");
}

void ADamagedFile() {
  const auto key = AllowedEncryptor();
  {
    const Folder folder;
    SecretsStore store = folder.Store();
    Check(store.Add("A", "a", key) == SecretWrite::kDone && store.Add("B", "b", key) == SecretWrite::kDone, "added");
    folder.Plant("secrets", "A", "in the clear");
    Check(store.Read({"A"}, key).state == SecretsState::kDamaged && store.Read({"A"}, key).values.empty(), "a value that was not sealed is not used");
    Check(store.Read({"B", "A"}, key).values.empty(), "nor the others of the same ask");
    Check(Read(folder, "B") == "b", "one beside it is");
    Check(store.List(key).state == SecretsState::kDamaged, "and the list says so");
    Check(store.Replace("A", "new", folder.Revision("A"), key) == SecretWrite::kDone && Read(folder, "A") == "new" && store.List(key).state == SecretsState::kOk, "replacing it puts it right");
    folder.Uproot("secrets.about", "version");
    Check(store.List(key).state == SecretsState::kDamaged && store.Add("C", "c", key) == SecretWrite::kDamaged, "names with no version are not this store's");
  }
  {
    const Folder folder;
    SecretsStore store = folder.Store();
    const std::string rubbish(5000, 'r');
    Check(base::CreateDirectory(folder.Secrets()) && base::WriteFile(store.StorePath(), rubbish), "a file that is no database");
    Check(store.List(key).state == SecretsState::kDamaged && store.Read({"A"}, key).state == SecretsState::kDamaged && store.Read({"A"}, key).missing.empty(), "cannot be read, which is not `not set`");
    Check(store.Add("A", "a", key) == SecretWrite::kDamaged && store.Remove("A", folder.Revision("A")) == SecretWrite::kDamaged, "nothing is written over it");
    std::string now;
    Check(base::ReadFileToString(store.StorePath(), &now) && now == rubbish, "it is as it was");
  }
  {
    const Folder folder;
    SecretsStore store = folder.Store();
    const base::FilePath elsewhere = folder.temp.GetPath().AppendASCII("elsewhere");
    Check(base::CreateDirectory(folder.Secrets()) && base::WriteFile(elsewhere, "") && base::CreateSymbolicLink(elsewhere, store.StorePath()), "a link in its place");
    Check(store.Add("A", "a", key) == SecretWrite::kDamaged && store.List(key).state == SecretsState::kDamaged, "is not followed");
    std::string now;
    Check(base::ReadFileToString(elsewhere, &now) && now.empty(), "and nothing is written through it");
  }
}

void ALaterVersion() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  Check(store.Add("A", ValueOf("A"), key) == SecretWrite::kDone, "added");
  folder.Plant("secrets.about", "version", "2");
  Check(store.List(key).state == SecretsState::kNewer && store.List(key).names == Names{"A"}, "a later version's file is known as one");
  Check(store.Read({"A"}, key).state == SecretsState::kNewer && store.Read({"A"}, key).values.empty(), "and not used");
  Check(store.Add("B", "b", key) == SecretWrite::kNewer && store.Replace("A", "a", folder.Revision("A"), key) == SecretWrite::kNewer && store.Remove("A", folder.Revision("A")) == SecretWrite::kNewer, "nor changed");
  folder.Plant("secrets.about", "version", "1");
  Check(Read(folder, "A") == ValueOf("A"), "it is as it was");
}

void AWriteCutShort() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  SecretsStore::SetFailCommitForTesting(true);
  Check(store.Add("A", "a", key) == SecretWrite::kDamaged, "the first add is cut short");
  SecretsStore::SetFailCommitForTesting(false);
  Check(store.List(key).state == SecretsState::kOk && store.List(key).names.empty(), "nothing is there, and nothing is wrong");
  Check(store.Add("A", "a", key) == SecretWrite::kDone, "and it can be added");
  SecretsStore::SetFailCommitForTesting(true);
  Check(store.Replace("A", "b", folder.Revision("A"), key) == SecretWrite::kDamaged && store.Remove("A", folder.Revision("A")) == SecretWrite::kDamaged && store.Add("B", "b", key) == SecretWrite::kDamaged, "the next ones too");
  SecretsStore::SetFailCommitForTesting(false);
  Check(Read(folder, "A") == "a" && store.List(key).names == Names{"A"}, "the old value is whole");
}

// The dialog was opened for a secret that another window changes before the person confirms.
void ChangedMeanwhile() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  Check(store.Add("A", "a", key) == SecretWrite::kDone, "added");
  const std::string seen = folder.Revision("A");
  Check(!seen.empty() && folder.Revision("A") == seen, "it has a revision, the same while nothing changes");
  Check(store.Replace("A", "b", seen, key) == SecretWrite::kDone, "the one that was seen is replaced");
  Check(folder.Revision("A") != seen, "and is another one then");
  const std::map<std::string, std::string> files = folder.Files();
  Check(store.Replace("A", "c", seen, key) == SecretWrite::kChanged && store.Remove("A", seen) == SecretWrite::kChanged, "one that was replaced meanwhile is neither replaced nor removed");
  Check(folder.Files() == files && Read(folder, "A") == "b", "nothing was written");
  Check(crescent::SecretWriteText(SecretWrite::kChanged).starts_with("It was changed meanwhile"), "and the person is told");
  // The same value again is another secret all the same: nobody can see that it is the same.
  const std::string second = folder.Revision("A");
  Check(store.Remove("A", second) == SecretWrite::kDone && store.Add("A", "b", key) == SecretWrite::kDone, "removed and added again");
  Check(store.Replace("A", "c", second, key) == SecretWrite::kChanged && store.Remove("A", second) == SecretWrite::kChanged && Read(folder, "A") == "b", "is not the one that was seen");
  Check(store.Remove("A", folder.Revision("A")) == SecretWrite::kDone, "removed");
  Check(store.Replace("A", "c", second, key) == SecretWrite::kNotSet && store.Remove("A", second) == SecretWrite::kNotSet, "one that is gone is said to be gone");
}

// Every way to look, with a key and without.
void LookAt(const Folder& folder) {
  SecretsStore store = folder.Store();
  for (const SecretsStore::Key& key : {SecretsStore::Key(AllowedEncryptor()), SecretsStore::Key(RefusedEncryptor()), SecretsStore::Key()}) {
    store.List(key);
    store.Read({"A"}, key);
    store.Read({"NOT_THERE"}, key);
  }
}

void LookingChangesNothing() {
  const auto key = AllowedEncryptor();
  const auto unchanged = [](const Folder& folder, const std::string& what) {
    const std::map<std::string, std::string> before = folder.Files();
    Check(before.size() == 1, what + " is one file");
    LookAt(folder);
    Check(folder.Files() == before, what + " is not changed by looking, and nothing is beside it");
  };
  // SQLite's header says in two bytes whether the file is used with a log (2) or with a rollback journal (1).
  const auto with_journal = [](const Folder& folder) {
    std::string bytes;
    Check(base::ReadFileToString(folder.Store().StorePath(), &bytes) && bytes.size() > 100 && bytes[18] == 2 && bytes[19] == 2, "the store's own files are used with a log");
    if (bytes.size() > 100) bytes[18] = bytes[19] = 1;
    folder.Leave(bytes);
  };
  {
    const Folder folder;
    folder.Leave("");
    unchanged(folder, "a file of no bytes");
    Check(folder.Store().List(key).state == SecretsState::kOk && folder.Store().List(key).names.empty(), "it holds no secrets");
    Check(folder.Store().Remove("A", "") == SecretWrite::kNotSet && folder.Files().begin()->second.empty(), "there is nothing to remove, which changes nothing");
    Check(folder.Store().Add("A", "a", key) == SecretWrite::kDone && Read(folder, "A") == "a", "and adding one makes it the store");
    unchanged(folder, "a store");
    with_journal(folder);
    unchanged(folder, "a store with a rollback journal");
    Check(folder.Store().Add("B", "b", key) == SecretWrite::kDone && Read(folder, "A") == "a" && Read(folder, "B") == "b", "which is a store like any other");
  }
  {
    const Folder folder;
    Check(folder.Store().Add("A", ValueOf("A"), key) == SecretWrite::kDone, "added");
    folder.Plant("secrets.about", "version", "2");
    with_journal(folder);
    unchanged(folder, "a later version's file");
    const std::map<std::string, std::string> before = folder.Files();
    const std::string seen = folder.Revision("A");
    Check(folder.Store().Add("B", "b", key) == SecretWrite::kNewer && folder.Store().Replace("A", "a", seen, key) == SecretWrite::kNewer && folder.Store().Remove("A", seen) == SecretWrite::kNewer,
          "a later version's file is not written to");
    Check(folder.Files() == before, "nor changed by trying");
  }
  {
    const Folder folder;
    folder.Leave(std::string(5000, 'r'));
    unchanged(folder, "a file that is no database");
  }
}

// The row of the sealed data key is gone, and the values are there. A new key beside them would make a store in which some open and some never do.
void TheDataKeyIsGone() {
  const Folder folder;
  SecretsStore store = folder.Store();
  const auto key = AllowedEncryptor();
  Check(store.Add("A", "a", key) == SecretWrite::kDone && store.Add("B", "b", key) == SecretWrite::kDone, "added");
  folder.Uproot("host.dek", "v1");
  Check(store.List(key).state == SecretsState::kDamaged && store.List(key).names == Names({"A", "B"}), "what is there is listed, as what cannot be read");
  Check(store.Read({"A"}, key).state == SecretsState::kDamaged, "and is not given");
  const std::map<std::string, std::string> before = folder.Files();
  Check(store.Add("C", "c", key) == SecretWrite::kDamaged && store.Replace("A", "x", folder.Revision("A"), key) == SecretWrite::kDamaged, "nothing is sealed beside them with a new key");
  Check(folder.Files() == before, "nothing was written");
  Check(store.Remove("A", folder.Revision("A")) == SecretWrite::kDone && store.Add("C", "c", key) == SecretWrite::kDamaged, "the person can remove one, and it is still so for the other");
  Check(store.Remove("B", folder.Revision("B")) == SecretWrite::kDone, "and that");
  Check(store.Add("A", "again", key) == SecretWrite::kDone && Read(folder, "A") == "again" && store.List(key).state == SecretsState::kOk, "then there is a store again");
}

// The files as they are when the browser is gone in the middle of the first write: copied while they are open, so no close has tidied them.
void WhatACrashLeaves() {
  const auto key = AllowedEncryptor();
  // The rows of a store with one secret, to be written again by hand.
  struct Row {
    std::string space, key, value;
  };
  std::vector<Row> rows;
  {
    const Folder folder;
    Check(folder.Store().Add("A", ValueOf("A"), key) == SecretWrite::kDone, "added");
    crescent::SyncSqliteStore file;
    Check(file.Open(folder.Store().StorePath()), "the file opens");
    const crescent_store* table = file.table();
    for (const char* space : {"host.dek", "secrets.about", "secrets"}) {
      std::pair<std::vector<Row>*, const char*> into(&rows, space);
      const auto keep = [](void* to, const uint8_t* name, size_t name_len, const uint8_t* value, size_t value_len) {
        const auto& [all, of] = *static_cast<std::pair<std::vector<Row>*, const char*>*>(to);
        all->push_back({of, std::string(reinterpret_cast<const char*>(name), name_len), std::string(reinterpret_cast<const char*>(value), value_len)});
        return 0;
      };
      Check(table->scan(table->user, space, Bytes(""), 0, keep, &into) == 0, "its rows are read");
    }
    file.Close();
  }
  Check(rows.size() == 3, "the key, the version and the value");

  // `left` gets the files as they are now.
  const auto crash = [](const Folder& from, const Folder& left, bool log_too) {
    const base::FilePath path = from.Store().StorePath();
    Check(base::CreateDirectory(left.Secrets()) && base::CopyFile(path, left.Store().StorePath()), "the file is copied");
    if (log_too) Check(base::CopyFile(base::FilePath(path.value() + "-wal"), base::FilePath(left.Store().StorePath().value() + "-wal")), "and its log");
  };
  const auto starts_over = [&key](const Folder& left, const std::string& what) {
    LookAt(left);
    Check(left.Store().List(key).state == SecretsState::kOk && left.Store().List(key).names.empty(), what + ": nothing is there, and nothing is wrong");
    Check(left.Store().Add("A", "a", key) == SecretWrite::kDone && Read(left, "A") == "a", what + ": the next add works");
  };
  const Folder folder;
  Check(base::CreateDirectory(folder.Secrets()), "a folder");
  crescent::SyncSqliteStore file;
  Check(file.Open(folder.Store().StorePath()), "the file is made");
  const Folder no_table, no_rows, not_committed, committed;
  crash(folder, no_table, /*log_too=*/false);
  crash(folder, no_rows, /*log_too=*/true);
  const crescent_store* table = file.table();
  Check(table->begin(table->user) == 0, "the first write begins");
  for (const Row& row : rows) {
    Check(table->put(table->user, row.space.c_str(), Bytes(row.key), row.key.size(), Bytes(row.value), row.value.size()) == 0, "a row is written");
  }
  crash(folder, not_committed, /*log_too=*/true);
  Check(table->commit(table->user) == 0, "and ends");
  crash(folder, committed, /*log_too=*/true);
  file.Close();

  Check(no_table.Files().size() == 1 && no_rows.Files().size() == 2, "each as it was left");
  const std::map<std::string, std::string> before = no_table.Files();
  LookAt(no_table);
  Check(no_table.Files() == before, "a file that no table was made in is not changed by looking");
  starts_over(no_table, "before the table");
  starts_over(no_rows, "before the first row");
  starts_over(not_committed, "in the middle of the write");
  Check(Read(committed, "A") == ValueOf("A") && Read(committed, "A") == ValueOf("A"), "after the write: the value is whole, read once and again");
  Check(committed.Store().Add("B", "b", key) == SecretWrite::kDone && Read(committed, "A") == ValueOf("A"), "and the next is added beside it");
}

// ---- The service ----

struct Keys {
  SecretsStore::Key key = AllowedEncryptor();
  std::vector<bool> asked;  // for each ask, whether a person waited
};

void TheService(base::test::TaskEnvironment& environment) {
  const Folder folder;
  Keys keys;
  SecretsService service;
  std::vector<std::string> told;
  const base::CallbackListSubscription subscription = service.OnChanged(base::BindLambdaForTesting([&](const std::string& name) { told.push_back(name); }));
  const auto add = [&](const std::string& name, const std::string& value) {
    std::optional<SecretWrite> result;
    service.Add(name, value, base::BindLambdaForTesting([&](SecretWrite written) { result = written; }));
    environment.RunUntilIdle();
    Check(result.has_value(), "an add is answered");
    return result.value_or(SecretWrite::kDamaged);
  };
  const auto replace = [&](const std::string& name, const std::string& value) {
    std::optional<SecretWrite> result;
    service.Replace(name, value, folder.Revision(name), base::BindLambdaForTesting([&](SecretWrite written) { result = written; }));
    environment.RunUntilIdle();
    Check(result.has_value(), "a replacement is answered");
    return result.value_or(SecretWrite::kDamaged);
  };
  const auto remove = [&](const std::string& name) {
    std::optional<SecretWrite> result;
    service.Remove(name, folder.Revision(name), base::BindLambdaForTesting([&](SecretWrite written) { result = written; }));
    environment.RunUntilIdle();
    Check(result.has_value(), "a removal is answered");
    return result.value_or(SecretWrite::kDamaged);
  };
  const auto list = [&](bool person_waits) {
    std::optional<SecretsListing> result;
    service.List(person_waits, base::BindLambdaForTesting([&](SecretsListing listing) { result = listing; }));
    environment.RunUntilIdle();
    Check(result.has_value(), "a listing is answered");
    return result.value_or(SecretsListing());
  };
  const auto values = [&](const Names& names) {
    SecretAnswer answer;
    bool answered = false;
    service.Values(names, base::BindLambdaForTesting([&](SecretAnswer given) {
                     answer = std::move(given);
                     answered = true;
                   }));
    environment.RunUntilIdle();
    Check(answered, "an ask for values is answered");
    return answer;
  };

  Check(!service.started() && list(false).state == SecretsState::kDamaged && add("A", "a") == SecretWrite::kDamaged && remove("A") == SecretWrite::kDamaged &&
            values({"A"}).problem == config::kSecretsUnreadableMessage,
        "before it knows where they are kept, every answer is that they cannot be read");
  service.Start(folder.temp.GetPath(), base::BindLambdaForTesting([&](bool person_waits, SecretsService::KeyCallback done) {
                  keys.asked.push_back(person_waits);
                  std::move(done).Run(keys.key);
                }));
  Check(service.started() && told.empty(), "started");

  Check(add("A", ValueOf("A")) == SecretWrite::kDone && add("B", "b") == SecretWrite::kDone, "added");
  Check(keys.asked == std::vector<bool>({true, true}), "the person saved it, so the system may ask them");
  Check(told == Names({"A", "B"}), "each change is told, by name");
  Check(add("A", "x") == SecretWrite::kExists && replace("C", "x") == SecretWrite::kNotSet && told.size() == 2, "what did not happen is not");
  keys.asked.clear();
  const SecretAnswer answer = values({"B", "A"});
  Check(answer.problem.empty() && answer.values == config::SecretValues({{"B", "b"}, {"A", ValueOf("A")}}), "the values of the names that were asked for");
  Check(values({"A", "C", "D"}).problem == config::MissingSecretsText({"C", "D"}) && values({"A", "C"}).values.empty(), "or which are not set, and no value");
  const SecretsListing listed = list(false);
  Check(listed.names == Names({"A", "B"}) && listed.revisions.size() == 2 && listed.revisions.at("A") == folder.Revision("A"), "listed, each with its revision");
  Check(keys.asked == std::vector<bool>(4, false), "none of this ever asks the person");

  keys.key = RefusedEncryptor();
  const SecretAnswer locked = values({"A"});
  Check(locked.problem == config::kSecretsUnreadableMessage && locked.values.empty(), "a locked store is not one with nothing set");
  told.clear();
  Check(list(true).state == SecretsState::kLocked && told.empty(), "asked again and refused again");
  Check(replace("A", "x") == SecretWrite::kLocked && told.empty(), "nothing is saved");
  keys.key = AllowedEncryptor();
  keys.asked.clear();
  Check(list(true).state == SecretsState::kOk && keys.asked == std::vector<bool>{true} && told == Names{""}, "asked again and given: everyone who uses one is told");
  keys.asked.clear();
  Check(remove("A") == SecretWrite::kDone && told == Names({"", "A"}) && keys.asked.empty(), "a removal needs no key");
  Check(values({"A"}).problem == config::MissingSecretsText({"A"}) && values({"B"}).values.size() == 1, "and it is not set from then on");

  // The two who use a value compare this right before the use (script_runner.cc, pages_fetch.cc).
  const SecretAnswer before = values({"B"});
  Check(add("B", "x") == SecretWrite::kExists && before.generation == crescent::SecretsGeneration(), "while nothing changes, a value that was read is the one there is");
  Check(replace("B", "new") == SecretWrite::kDone && before.generation != crescent::SecretsGeneration(), "after a change it is told apart");
  const SecretAnswer after = values({"B"});
  Check(after.generation == crescent::SecretsGeneration() && after.values == config::SecretValues({{"B", "new"}}), "and what is read then is the new one");
  std::optional<SecretWrite> stale;
  service.Replace("B", "x", "another revision", base::BindLambdaForTesting([&](SecretWrite written) { stale = written; }));
  environment.RunUntilIdle();
  Check(stale == SecretWrite::kChanged && values({"B"}).values == after.values, "one that was changed meanwhile is not replaced");
  stale.reset();
  service.Remove("B", "another revision", base::BindLambdaForTesting([&](SecretWrite written) { stale = written; }));
  environment.RunUntilIdle();
  Check(stale == SecretWrite::kChanged && values({"B"}).values == after.values, "nor removed");
}

// Who waits for an answer may let go of the service in it.
void AServiceLetGoOf(base::test::TaskEnvironment& environment) {
  const Folder folder;
  const auto start = [&folder] {
    auto service = std::make_unique<SecretsService>();
    service->Start(folder.temp.GetPath(), base::BindLambdaForTesting([](bool, SecretsService::KeyCallback done) { std::move(done).Run(AllowedEncryptor()); }));
    return service;
  };
  std::unique_ptr<SecretsService> service = start();
  service->Add("A", "a", base::BindLambdaForTesting([&service](SecretWrite) { service.reset(); }));
  environment.RunUntilIdle();
  Check(!service && Read(folder, "A") == "a", "after a write");
  service = start();
  service->List(/*person_waits=*/true, base::BindLambdaForTesting([&service](SecretsListing) { service.reset(); }));
  environment.RunUntilIdle();
  Check(!service, "and after a listing");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment environment;
  NothingIsMadeByLooking();
  AddReplaceRemove();
  TheLimit();
  AKeyThatCannotBeHad();
  ADamagedFile();
  ALaterVersion();
  AWriteCutShort();
  ChangedMeanwhile();
  LookingChangesNothing();
  TheDataKeyIsGone();
  WhatACrashLeaves();
  TheService(environment);
  AServiceLetGoOf(environment);
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
