// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/prefs_on_disk.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "crescent/import_persistence.h"

namespace crescent {
namespace {

struct Expected {
  base::FilePath file;
  base::DictValue present;
  std::vector<std::string> absent;
};

std::set<base::FilePath> NotOnDisk(const std::vector<Expected>& expected) {
  std::set<base::FilePath> missing;
  for (const Expected& one : expected) {
    // A store with none of these preferences set has nothing that could be lost (and a new one may have no file yet).
    if (one.present.empty()) continue;
    if (!VerifyPreferencesAndAbsent(one.file, one.present, one.absent)) missing.insert(one.file);
  }
  return missing;
}

}  // namespace

void MarkForWriting(PrefService* prefs, const std::string& key) {
  const PrefService::Preference* preference = prefs->FindPreference(key);
  if (!preference || preference->IsDefaultValue()) return;
  // The end of an update reports the preference as changed, which schedules a write.
  if (preference->GetType() == base::Value::Type::LIST) {
    ScopedListPrefUpdate update(prefs, key);
    update.Get();
  } else if (preference->GetType() == base::Value::Type::DICT) {
    ScopedDictPrefUpdate update(prefs, key);
    update.Get();
  }
}

void ExpectOnDisk(const PrefService& prefs, const std::vector<std::string>& keys, base::DictValue* present, std::vector<std::string>* absent) {
  for (const std::string& key : keys) {
    const PrefService::Preference* preference = prefs.FindPreference(key);
    if (!preference) continue;
    if (preference->IsDefaultValue()) absent->push_back(key);
    else present->Set(key, preference->GetValue()->Clone());
  }
}

void CommitAndCheckOnDisk(const std::vector<StoredPrefs>& stores, const std::vector<std::string>& keys, base::OnceCallback<void(std::set<base::FilePath>)> then, base::TimeDelta patience) {
  std::vector<Expected> expected;
  for (const StoredPrefs& store : stores) {
    Expected one;
    one.file = store.file;
    for (const std::string& key : keys) MarkForWriting(store.prefs, key);
    ExpectOnDisk(*store.prefs, keys, &one.present, &one.absent);
    expected.push_back(std::move(one));
  }
  // Looked at once: when every store has answered, or when the wait is over, and then the files of the stores that have. One that has not is not written.
  struct Waiting {
    std::vector<Expected> expected;
    std::vector<bool> answered;
    size_t left = 0;
    base::OnceCallback<void(std::set<base::FilePath>)> then;
  };
  auto waiting = std::make_shared<Waiting>();
  waiting->answered.resize(expected.size());
  waiting->left = expected.size();
  waiting->expected = std::move(expected);
  waiting->then = std::move(then);
  const auto look = [](std::shared_ptr<Waiting> waiting) {
    if (!waiting->then) return;
    std::set<base::FilePath> silent;
    std::vector<Expected> written;
    for (size_t i = 0; i < waiting->expected.size(); ++i) {
      if (waiting->answered[i]) written.push_back(std::move(waiting->expected[i]));
      else silent.insert(waiting->expected[i].file);
    }
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                                 base::BindOnce(
                                                     [](std::vector<Expected> written, std::set<base::FilePath> silent) {
                                                       silent.merge(NotOnDisk(written));
                                                       return silent;
                                                     },
                                                     std::move(written), std::move(silent)),
                                                 std::move(waiting->then));
  };
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(look, waiting), patience);
  if (stores.empty()) look(waiting);
  for (size_t i = 0; i < stores.size(); ++i) {
    stores[i].prefs->CommitPendingWrite(base::BindOnce(
        [](std::shared_ptr<Waiting> waiting, void (*look)(std::shared_ptr<Waiting>), size_t i) {
          waiting->answered[i] = true;
          if (--waiting->left == 0) look(waiting);
        },
        waiting, static_cast<void (*)(std::shared_ptr<Waiting>)>(look), i));
  }
}

}  // namespace crescent
