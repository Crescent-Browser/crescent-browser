// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/secrets_service.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/thread_pool.h"
#include "components/os_crypt/async/common/encryptor.h"

namespace crescent {
namespace {

// A value on its way to the store. It is written over once the store has it.
SecretWrite WriteOnDisk(const base::FilePath& data_folder, const std::string& name, std::string value, const std::optional<std::string>& revision, SecretsStore::Key key) {
  SecretsStore store(data_folder);
  const SecretWrite result = revision ? store.Replace(name, value, *revision, key) : store.Add(name, value, key);
  config::WipeText(&value);
  return result;
}

SecretsListing ListOnDisk(const base::FilePath& data_folder, SecretsStore::Key key) { return SecretsStore(data_folder).List(key); }

SecretWrite RemoveOnDisk(const base::FilePath& data_folder, const std::string& name, const std::string& revision) { return SecretsStore(data_folder).Remove(name, revision); }

SecretAnswer ReadOnDisk(const base::FilePath& data_folder, const std::vector<std::string>& names, SecretsStore::Key key) {
  SecretAnswer answer;  // before the read: SecretAnswer::generation
  SecretsRead read = SecretsStore(data_folder).Read(names, key);
  if (!read.missing.empty()) {
    answer.problem = config::MissingSecretsText(read.missing);
  } else if (read.state != SecretsState::kOk) {
    answer.problem = config::kSecretsUnreadableMessage;
  } else {
    answer.values = std::move(read.values);
  }
  return answer;
}

}  // namespace

// static
SecretsService& SecretsService::Get() {
  static base::NoDestructor<SecretsService> service;
  return *service;
}

SecretsService::SecretsService() = default;
SecretsService::~SecretsService() = default;

void SecretsService::Start(const base::FilePath& data_folder, KeySource key_source) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (started()) return;
  data_folder_ = data_folder;
  key_source_ = std::move(key_source);
  // A value that is being saved is saved also when the browser is told to quit.
  files_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
}

void SecretsService::List(bool person_waits, ListCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!started()) {
    SecretsListing listing;
    listing.state = SecretsState::kDamaged;
    std::move(done).Run(std::move(listing));
    return;
  }
  key_source_.Run(person_waits, base::BindOnce(
                                    [](base::WeakPtr<SecretsService> service, bool waits, ListCallback listed, SecretsStore::Key key) {
                                      if (!service) return;
                                      service->files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ListOnDisk, service->data_folder_, std::move(key)),
                                                                                  base::BindOnce(&SecretsService::Listed, service, waits, std::move(listed)));
                                    },
                                    weak_.GetWeakPtr(), person_waits, std::move(done)));
}

void SecretsService::Listed(bool person_waits, ListCallback done, SecretsListing listing) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const bool opened = person_waits && listing.state == SecretsState::kOk;
  const base::WeakPtr<SecretsService> self = weak_.GetWeakPtr();  // the callback may let go of this
  std::move(done).Run(std::move(listing));
  if (self && opened) changed_.Notify(std::string());
}

void SecretsService::Add(const std::string& name, std::string value, WriteCallback done) { Write(name, std::move(value), std::nullopt, std::move(done)); }
void SecretsService::Replace(const std::string& name, std::string value, const std::string& revision, WriteCallback done) {
  Write(name, std::move(value), revision, std::move(done));
}

void SecretsService::Write(const std::string& name, std::string value, std::optional<std::string> revision, WriteCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!started()) {
    config::WipeText(&value);
    std::move(done).Run(SecretWrite::kDamaged);
    return;
  }
  key_source_.Run(/*person_waits=*/true, base::BindOnce(
                                             [](base::WeakPtr<SecretsService> service, const std::string& secret, std::string text, std::optional<std::string> seen, WriteCallback written,
                                                SecretsStore::Key key) {
                                               if (!service) return;
                                               service->files_->PostTaskAndReplyWithResult(
                                                   FROM_HERE, base::BindOnce(&WriteOnDisk, service->data_folder_, secret, std::move(text), std::move(seen), std::move(key)),
                                                   base::BindOnce(&SecretsService::Written, service, secret, std::move(written)));
                                             },
                                             weak_.GetWeakPtr(), name, std::move(value), std::move(revision), std::move(done)));
}

void SecretsService::Remove(const std::string& name, const std::string& revision, WriteCallback done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!started()) {
    std::move(done).Run(SecretWrite::kDamaged);
    return;
  }
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&RemoveOnDisk, data_folder_, name, revision),
                                     base::BindOnce(&SecretsService::Written, weak_.GetWeakPtr(), name, std::move(done)));
}

void SecretsService::Written(const std::string& name, WriteCallback done, SecretWrite result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const base::WeakPtr<SecretsService> self = weak_.GetWeakPtr();  // the callback may let go of this
  std::move(done).Run(result);
  if (self && result == SecretWrite::kDone) changed_.Notify(name);
}

void SecretsService::Values(const std::vector<std::string>& names, base::OnceCallback<void(SecretAnswer)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!started()) {
    SecretAnswer answer;
    answer.problem = config::kSecretsUnreadableMessage;
    std::move(done).Run(std::move(answer));
    return;
  }
  key_source_.Run(/*person_waits=*/false, base::BindOnce(
                                              [](base::WeakPtr<SecretsService> service, std::vector<std::string> wanted, base::OnceCallback<void(SecretAnswer)> answered,
                                                 SecretsStore::Key key) {
                                                if (!service) return;
                                                service->files_->PostTaskAndReplyWithResult(
                                                    FROM_HERE, base::BindOnce(&ReadOnDisk, service->data_folder_, std::move(wanted), std::move(key)), std::move(answered));
                                              },
                                              weak_.GetWeakPtr(), names, std::move(done)));
}

base::CallbackListSubscription SecretsService::OnChanged(base::RepeatingCallback<void(const std::string& name)> changed) { return changed_.Add(std::move(changed)); }

}  // namespace crescent
