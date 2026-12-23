// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/prefs_on_disk.h"

#include <memory>
#include <utility>

#include "base/barrier_closure.h"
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
  std::set<base::FilePath> files;
  for (const StoredPrefs& store : stores) {
    Expected one;
    one.file = store.file;
    files.insert(store.file);
    for (const std::string& key : keys) MarkForWriting(store.prefs, key);
    ExpectOnDisk(*store.prefs, keys, &one.present, &one.absent);
    expected.push_back(std::move(one));
  }
  // The first answer is the answer: the check's, or the wait's end.
  using Then = base::OnceCallback<void(std::set<base::FilePath>)>;
  const auto waiting = std::make_shared<Then>(std::move(then));
  const auto answer = [](std::shared_ptr<Then> waiting, std::set<base::FilePath> missing) {
    if (*waiting) std::move(*waiting).Run(std::move(missing));
  };
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(answer, waiting, std::move(files)), patience);
  auto check = base::BindOnce(
      [](std::vector<Expected> expected, Then then) {
        base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                                     base::BindOnce(&NotOnDisk, std::move(expected)), std::move(then));
      },
      std::move(expected), base::BindOnce(answer, waiting));
  auto barrier = base::BarrierClosure(stores.size(), std::move(check));
  for (const StoredPrefs& store : stores) store.prefs->CommitPendingWrite(barrier);
}

}  // namespace crescent
