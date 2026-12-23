// Copyright 2026 Crescent Authors. MIT License.
// The person's secrets for the whole browser (v0.2 step 5): Settings > Advanced > Secrets lists, adds, replaces and removes them, and the program runner and the pages ask
// for the values of the names an entry holds. Nothing else asks: no file, script, mod, page or control verb sets, lists or reads one.
//
// UI thread. The file (secrets_store.h) is read and written on a blocking sequence of its own, one call at a time.
#ifndef CRESCENT_SECRETS_SERVICE_H_
#define CRESCENT_SECRETS_SERVICE_H_

#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "crescent/secret_source.h"
#include "crescent/secrets_store.h"

namespace crescent {

class SecretsService {
 public:
  using KeyCallback = base::OnceCallback<void(SecretsStore::Key)>;
  // Gives the key that seals the values. `person_waits`: a person asked for this (Add, Replace, Try again), so the system may ask them again; otherwise it never does.
  // Always answers, with null or a key that cannot seal when there is none.
  using KeySource = base::RepeatingCallback<void(bool person_waits, KeyCallback)>;
  using ListCallback = base::OnceCallback<void(SecretsListing)>;
  using WriteCallback = base::OnceCallback<void(SecretWrite)>;

  // The browser's one. Tests make their own.
  static SecretsService& Get();
  SecretsService();
  SecretsService(const SecretsService&) = delete;
  SecretsService& operator=(const SecretsService&) = delete;
  ~SecretsService();

  // Once, before anything else is asked. Until then every answer is that the secrets cannot be read.
  void Start(const base::FilePath& data_folder, KeySource key_source);
  bool started() const { return !data_folder_.empty(); }

  // `person_waits`: Try again. When that opens what was locked, everyone who uses a secret is told.
  void List(bool person_waits, ListCallback done);
  void Add(const std::string& name, std::string value, WriteCallback done);
  // `revision`: the one the person saw in the listing. If it is another one by now, nothing is done (SecretWrite::kChanged).
  void Replace(const std::string& name, std::string value, const std::string& revision, WriteCallback done);
  void Remove(const std::string& name, const std::string& revision, WriteCallback done);

  // The values of `names`, for one use (SecretSource).
  void Values(const std::vector<std::string>& names, base::OnceCallback<void(SecretAnswer)> done);

  // Told after a secret was added, replaced or removed, with its name; with an empty name when all of them may be different.
  base::CallbackListSubscription OnChanged(base::RepeatingCallback<void(const std::string& name)> changed);

 private:
  void Listed(bool person_waits, ListCallback done, SecretsListing listing);
  // No `revision`: Add.
  void Write(const std::string& name, std::string value, std::optional<std::string> revision, WriteCallback done);
  void Written(const std::string& name, WriteCallback done, SecretWrite result);

  base::FilePath data_folder_;
  KeySource key_source_;
  scoped_refptr<base::SequencedTaskRunner> files_;
  base::RepeatingCallbackList<void(const std::string&)> changed_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<SecretsService> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_SECRETS_SERVICE_H_
