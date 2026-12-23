// Copyright 2026 Crescent Authors. MIT License.
// The file that keeps the person's secrets (v0.2 step 5; docs/plans/v0.2/files-and-rules.md 0.6): <data folder>/Crescent Secrets/secrets, one for the browser. A row is a
// name, in the clear (the config files hold it too), and its value, sealed with a data key that the system's Keychain protects (sync_sealed_store.h). There is no Keychain
// item for each secret: that would make the system ask again and again. The folder is not `Crescent Sync`: that one is moved aside when the Hub moves.
//
// Every answer that is not "here it is" is one of its own: a name that is not set, a key that cannot be had, a file that cannot be read and a file of a newer version are
// not the same, and none of them changes the file. A file that is not there holds no secrets, and is made by the first Add only. A file that is there is opened to be read
// only, and to be written only once it was found good: a file of another version, or of another program, is left as it is, byte for byte.
//
// Each sealed value begins with a nonce of its own, new at each write. It is the secret's revision: whoever asks to replace or remove one names the revision they saw.
//
// It blocks, and holds nothing open between two calls. POSIX only, like the file layer under it.
#ifndef CRESCENT_SECRETS_STORE_H_
#define CRESCENT_SECRETS_STORE_H_

#include <map>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include <native/core/config/secrets.h>

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {

inline constexpr char kSecretsFolderName[] = "Crescent Secrets";
inline constexpr char kSecretsFileName[] = "secrets";

enum class SecretsState {
  kOk,
  kLocked,   // the system did not give the key: nothing can be opened or saved now
  kDamaged,  // the file cannot be read, or a value in it does not open with the key
  kNewer,    // written by a later version of Crescent: left alone
};
// A sentence for a person; empty for kOk.
std::string SecretsStateText(SecretsState state);

struct SecretsListing {
  SecretsListing();
  SecretsListing(const SecretsListing&);
  SecretsListing& operator=(const SecretsListing&);
  ~SecretsListing();
  SecretsState state = SecretsState::kOk;
  std::vector<std::string> names;                // in byte order; also when the key cannot be had
  std::map<std::string, std::string> revisions;  // of each of them, for Replace and Remove
};

struct SecretsRead {
  SecretsRead();
  SecretsRead(SecretsRead&&);
  SecretsRead& operator=(SecretsRead&&);
  ~SecretsRead();
  SecretsState state = SecretsState::kOk;
  std::vector<std::string> missing;  // those of the names that are not set; then there are no values
  config::SecretValues values;       // all of them, or none
};

enum class SecretWrite { kDone, kBadName, kBadValue, kExists, kNotSet, kChanged, kFull, kLocked, kDamaged, kNewer };
// A sentence for a person; empty for kDone. Never holds the value.
std::string SecretWriteText(SecretWrite result);

class SecretsStore {
 public:
  using Key = scoped_refptr<const os_crypt_async::Encryptor>;

  explicit SecretsStore(base::FilePath data_folder);
  SecretsStore(const SecretsStore&) = delete;
  SecretsStore& operator=(const SecretsStore&) = delete;
  ~SecretsStore();

  base::FilePath StorePath() const;

  // The names, and whether every value opens now.
  SecretsListing List(const Key& key);
  // The values of `names`. What is not set is said before the key is needed.
  SecretsRead Read(const std::vector<std::string>& names, const Key& key);
  // Add refuses a name that is there and Replace one that is not: with two Settings windows open, neither does something the person did not see.
  SecretWrite Add(const std::string& name, const std::string& value, const Key& key);
  // Replace and Remove do nothing to a secret that was changed since `revision` (SecretsListing::revisions).
  SecretWrite Replace(const std::string& name, const std::string& value, const std::string& revision, const Key& key);
  // Needs no key. With the last secret the data key goes too, so that secrets whose key is lost can be removed and added again.
  SecretWrite Remove(const std::string& name, const std::string& revision);

  // Tests only: the next write is not committed, as if the browser had ended there.
  static void SetFailCommitForTesting(bool fail);

 private:
  // No `revision`: Add.
  SecretWrite Put(const std::string& name, const std::string& value, const std::string* revision, const Key& key);

  const base::FilePath data_folder_;
};

}  // namespace crescent

#endif  // CRESCENT_SECRETS_STORE_H_
