// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_grants.h"

#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string_view>
#include <utility>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/stringprintf.h"
#include "base/task/bind_post_task.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "native/core/control/server_files.h"
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {

namespace {

// "2026-12-13T09:20:11Z"
std::string Now() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d-%02d-%02dT%02d:%02d:%02dZ", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
}

// Refuses a link, a pipe, a second name and another user's file, and waits on none of them.
std::pair<control::PrivateRead, std::string> ReadFile(const std::string& folder) {
  std::pair<control::PrivateRead, std::string> file{control::PrivateRead::kAbsent, std::string()};
  file.first = control::ReadPrivateFile(folder, kGrantsFileName, geteuid(), control::kMaxGrantsFile, &file.second);
  return file;
}

// The whole file or nothing: a new one takes the old one's place.
bool WriteFile(const std::string& folder, const std::string& bytes) {
  std::string why;
  return !bytes.empty() && control::MakePrivateFolder(folder, geteuid(), &why) &&
         control::WritePrivateFile(base::FilePath(folder).AppendASCII(kGrantsFileName).value(), bytes, &why);
}

base::FilePath GrantsFileIn(const base::FilePath& folder) { return folder.AppendASCII(kGrantsFileName); }

void DeleteStoredFile(const base::FilePath& folder) { base::DeleteFile(GrantsFileIn(folder)); }

// The last file would open again, with what was since removed: it goes, and the key with it.
void DropStored(const GrantsKeyStore& store, const base::FilePath& folder) {
  DeleteStoredFile(folder);
  store.forget.Run();
}

std::optional<std::string> Seal(const control::GrantsKey& key, const std::string& data_folder, const std::string& table) {
  sync::providers::OpenSslCrypto crypto;
  return control::SealGrantsFile(*crypto.table(), key, data_folder, table);
}

std::optional<control::GrantsKey> NewKey() {
  sync::providers::OpenSslCrypto crypto;
  control::GrantsKey key;
  const crescent_crypto* table = crypto.table();
  if (table->random_bytes(table->user, key.key.data(), key.key.size()) != 0) return std::nullopt;
  return key;
}

// The key, and, when the system did not give it, whether the keychain was unlocked just then: it was then refused and not merely locked.
struct KeyToWrite {
  GrantsKeyStore::Found found;
  bool unlocked = false;
};
KeyToWrite ReadKeyToWrite(const GrantsKeyStore& store) {
  KeyToWrite key{store.read.Run()};
  if (key.found.state == GrantsKeyStore::Found::State::kLocked) key.unlocked = store.unlocked.Run();
  return key;
}

// Keeps the number with the system, then writes the file that carries it: an older copy is never newer than what the system holds. One task, so that nothing
// comes between the two: a stop between them leaves a file older than the number, which is refused.
struct Kept {
  control::GrantsKeyWrite key;
  bool file_written = false;
  bool unlocked = false;  // when the system gave no answer, as above
};
Kept KeepThenWrite(const GrantsKeyStore& store, const control::GrantsKey& key, const std::string& folder, const std::string& file) {
  Kept kept{store.write.Run(key)};
  if (kept.key == control::GrantsKeyWrite::kKept) kept.file_written = WriteFile(folder, file);
  if (kept.key == control::GrantsKeyWrite::kNoAnswer) kept.unlocked = store.unlocked.Run();
  return kept;
}

}  // namespace

GrantsKeyStore::GrantsKeyStore() = default;
GrantsKeyStore::GrantsKeyStore(const GrantsKeyStore&) = default;
GrantsKeyStore& GrantsKeyStore::operator=(const GrantsKeyStore&) = default;
GrantsKeyStore::~GrantsKeyStore() = default;

GrantsKeyStore ItemGrantsKeys(base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()> item, base::RepeatingCallback<control::ItemOwner()> owner) {
  GrantsKeyStore store;
  store.read = base::BindRepeating(
      [](const base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()>& make, const base::RepeatingCallback<control::ItemOwner()>& self) {
        return control::ReadGrantsKey(*make.Run(), self.Run());
      },
      item, owner);
  store.write = base::BindRepeating(
      [](const base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()>& make, const base::RepeatingCallback<control::ItemOwner()>& self,
         const control::GrantsKey& key) { return control::WriteGrantsKey(*make.Run(), self.Run(), key); },
      item, owner);
  store.forget = base::BindRepeating([](const base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()>& make) { make.Run()->Delete(); }, item);
  store.unlocked = base::BindRepeating([](const base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()>& make) { return make.Run()->Unlocked(); }, item);
  return store;
}

ControlGrants::ControlGrants(base::FilePath control_folder, GrantsKeyStore key_store, scoped_refptr<base::SequencedTaskRunner> file_runner)
    : folder_(std::move(control_folder)),
      data_folder_(folder_.DirName().value()),
      key_store_(std::move(key_store)),
      file_runner_(std::move(file_runner)),
      key_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})) {}

ControlGrants::~ControlGrants() = default;

void ControlGrants::Load() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (loading_ || loaded_) return;
  loading_ = true;
  if (key_store_.memory_only) return Loaded();
  file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadFile, folder_.value()),
                                           base::BindOnce(&ControlGrants::OnFile, weak_.GetWeakPtr()));
}

void ControlGrants::OnFile(FileRead file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto& [state, bytes] = file;
  // No file, no key asked for.
  if (state == control::PrivateRead::kAbsent) return Loaded();
  if (state == control::PrivateRead::kRefused) {
    file_state_ = FileState::kBad;
    return Loaded();
  }
  if (!key_store_) {
    Take(bytes);
    return Loaded();
  }
  key_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(key_store_.read),
                                          base::BindOnce(&ControlGrants::OnKeyForReading, weak_.GetWeakPtr(), std::move(bytes)));
}

void ControlGrants::OnKeyForReading(std::string bytes, GrantsKeyStore::Found found) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  switch (found.state) {
    case GrantsKeyStore::Found::State::kFound:
      Use(found.key, bytes);
      break;
    case GrantsKeyStore::Found::State::kAbsent:
      file_state_ = FileState::kBad;  // a file with no key kept for it is not one this browser wrote
      break;
    case GrantsKeyStore::Found::State::kForeign:
      file_state_ = FileState::kForeign;
      break;
    case GrantsKeyStore::Found::State::kLocked:
      file_state_ = FileState::kLocked;
      break;
  }
  Loaded();
}

void ControlGrants::Use(const control::GrantsKey& key, const std::string& bytes) {
  generation_ = key.generation;
  sync::providers::OpenSslCrypto crypto;
  const control::OpenedGrantsFile opened = control::OpenGrantsFile(*crypto.table(), key, data_folder_, bytes);
  switch (opened.state) {
    case control::OpenedGrantsFile::State::kRead:
      Take(opened.table);
      break;
    case control::OpenedGrantsFile::State::kBad:
      file_state_ = FileState::kBad;
      break;
    case control::OpenedGrantsFile::State::kOld:
      file_state_ = FileState::kOld;
      break;
  }
}

void ControlGrants::Take(const std::string& text) {
  const std::optional<control::GrantTable> table = control::GrantTable::Parse(text);
  if (!table) {
    file_state_ = FileState::kBad;
    return;
  }
  // Beside what the person allowed while the file could not be read.
  control::GrantTable both = gate_.stored();
  const command::Actor person{command::ActorType::kUser, "settings"};
  for (const control::Grant& grant : table->grants()) both.Add(person, grant);
  gate_.SetStored(std::move(both));
}

void ControlGrants::Loaded() {
  if (file_state_ == FileState::kBad || file_state_ == FileState::kForeign || file_state_ == FileState::kOld) {
    LOG(WARNING) << "Crescent control: the grants file does not open; nothing it holds is used";
  }
  loaded_ = true;
  loading_ = false;
  std::vector<base::OnceClosure> waiting = std::move(waiting_for_load_);
  waiting_for_load_.clear();
  for (base::OnceClosure& done : waiting) std::move(done).Run();
  Changed();
}

void ControlGrants::WhenLoaded(base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (loaded_) return std::move(done).Run();
  waiting_for_load_.push_back(std::move(done));
  Load();
}

ControlGrants::Settled ControlGrants::Answer(const command::Actor& by,
                                             uint64_t ticket,
                                             control::PromptChoice choice,
                                             int64_t now_ms,
                                             control::SiteAccess access) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  Settled settled = gate_.Answer(by, ticket, choice, now_ms, Now(), access);
  if (gate_.stored().Serialize() != before) Save(/*removed=*/false);
  Changed();
  return settled;
}

bool ControlGrants::Remove(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  if (!gate_.Remove(by, actor, capability, profile)) return false;
  if (gate_.stored().Serialize() != before) Save(/*removed=*/true);
  Changed();
  return true;
}

bool ControlGrants::AllowRefused(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  std::optional<Settled> settled = gate_.AllowRefused(by, actor, capability, profile, Now());
  if (!settled) return false;
  if (gate_.stored().Serialize() != before) Save(/*removed=*/false);
  Changed();
  if (settled_) settled_.Run(std::move(*settled));
  return true;
}

void ControlGrants::CloseAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  gate_.CloseAll();
  Changed();
}

void ControlGrants::Save(bool removed) {
  // Before the file has been read, writing would lose what it holds. Nothing can ask for a change that early: the prompt and Settings wait for the read.
  if (!loaded_ || key_store_.memory_only) return;
  if (!key_store_) {
    file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&WriteFile, folder_.value(), gate_.stored().Serialize()),
                                             base::BindOnce(&ControlGrants::PlainWritten, weak_.GetWeakPtr()));
    return;
  }
  ++changes_;
  if (removed) removal_ = changes_;
  // The saved file was never read and the removal deletes it: what else it held is gone.
  if (removed && file_state_ == FileState::kLocked) dropped_unread_ = true;
  // The person is here and has just changed something: a failure to come is not retried while the keychain stays unlocked.
  try_when_unlocked_ = false;
  if (!saving_) return StartSave();
  // The save under way may be waiting for the person, and the saved file still has what was just removed. The next save writes it anew.
  if (removed) file_runner_->PostTask(FROM_HERE, base::BindOnce(&DeleteStoredFile, folder_));
}

void ControlGrants::StartSave() {
  saving_ = true;
  waiting_ = Unsaved::kNotWaiting;
  // A removal has to hold at the next start even if the system never answers: the saved file goes before the key is asked for.
  if (removal_ > saved_) {
    file_runner_->PostTaskAndReply(FROM_HERE, base::BindOnce(&DeleteStoredFile, folder_),
                                   base::BindOnce(&ControlGrants::AskKeyForWriting, weak_.GetWeakPtr()));
    return;
  }
  AskKeyForWriting();
}

void ControlGrants::AskKeyForWriting() {
  // The write that follows the key takes the table as it is by then.
  key_runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadKeyToWrite, key_store_),
      base::BindOnce(
          [](base::WeakPtr<ControlGrants> self, KeyToWrite key) {
            if (self) self->OnKeyForWriting(key.found, key.unlocked);
          },
          weak_.GetWeakPtr()));
}

void ControlGrants::OnKeyForWriting(GrantsKeyStore::Found found, bool unlocked) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  switch (found.state) {
    case GrantsKeyStore::Found::State::kFound:
      // A file that was never opened for want of the key is read first, so that what it holds is not written over.
      if (file_state_ == FileState::kLocked) {
        file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadFile, folder_.value()),
                                                 base::BindOnce(&ControlGrants::OnFileBeforeWriting, weak_.GetWeakPtr(), found.key, removal_));
        return;
      }
      return WriteSealed(found.key);
    case GrantsKeyStore::Found::State::kAbsent:
    case GrantsKeyStore::Found::State::kForeign: {
      // There is none, or it was replaced: a new key, never the last one.
      const std::optional<control::GrantsKey> made = NewKey();
      if (made) return WriteSealed(*made);
      return GiveUp(changes_);
    }
    case GrantsKeyStore::Found::State::kLocked:
      // Nothing more is asked of the system now: a second question would follow the one just refused. A file that only gained since it was saved stays.
      return Wait(unlocked);
  }
}

void ControlGrants::OnFileBeforeWriting(control::GrantsKey key, uint64_t removal, FileRead file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  file_state_ = FileState::kFine;
  // Something was removed while the file was being read: what was read may still hold it, and the file is deleted.
  if (removal == removal_ && file.first == control::PrivateRead::kOk) Use(key, file.second);
  WriteSealed(key);
}

void ControlGrants::WriteSealed(control::GrantsKey key) {
  generation_ = std::max(generation_, key.generation) + 1;
  key.generation = generation_;
  const std::optional<std::string> file = Seal(key, data_folder_, gate_.stored().Serialize());
  if (!file) return GiveUp(changes_);
  key_runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&KeepThenWrite, key_store_, key, folder_.value(), *file),
      base::BindOnce(
          [](base::WeakPtr<ControlGrants> self, uint64_t change, Kept kept) {
            if (!self) return;
            switch (kept.key) {
              case control::GrantsKeyWrite::kKept:
                return self->OnSaved(change, kept.file_written ? Saved::kWritten : Saved::kFileNotWritten);
              case control::GrantsKeyWrite::kNoAnswer:
                return self->Wait(kept.unlocked);
              case control::GrantsKeyWrite::kFailed:
                return self->GiveUp(change);
            }
          },
          weak_.GetWeakPtr(), changes_));
}

void ControlGrants::GiveUp(uint64_t change) {
  key_runner_->PostTask(FROM_HERE, base::BindOnce(&DropStored, key_store_, folder_));
  OnSaved(change, Saved::kKeyNotKept);
}

void ControlGrants::OnSaved(uint64_t change, Saved saved) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  file_state_ = saved == Saved::kWritten ? FileState::kFine : FileState::kNotSaved;
  if (saved != Saved::kWritten) LOG(ERROR) << "Crescent control: the grants file could not be written";
  saved_ = change;
  saving_ = false;
  waiting_ = Unsaved::kNotWaiting;
  // Changed meanwhile: that is saved too.
  if (changes_ != saved_) return StartSave();
  retry_.Stop();
  watch_.RunAndReset();
  Changed();
}

void ControlGrants::Wait(bool unlocked) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  saving_ = false;
  waiting_ = unlocked ? Unsaved::kRefused : Unsaved::kForUnlock;
  // Locked when it failed: the next time the keychain is seen unlocked is worth a try. Unlocked, it was refused, and a try would only ask the person again.
  try_when_unlocked_ = !unlocked;
  if (!watch_ && key_store_.watch_unlock) {
    watch_ = key_store_.watch_unlock.Run(base::BindPostTaskToCurrentDefault(base::BindRepeating(&ControlGrants::OnUnlockEvent, weak_.GetWeakPtr())));
  }
  if (!retry_.IsRunning()) retry_.Start(FROM_HERE, key_store_.retry_every, base::BindRepeating(&ControlGrants::Retry, weak_.GetWeakPtr()));
  Changed();
}

void ControlGrants::Retry() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (saving_ || changes_ == saved_) return;
  key_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(key_store_.unlocked),
                                          base::BindOnce(&ControlGrants::OnUnlocked, weak_.GetWeakPtr()));
}

void ControlGrants::OnUnlocked(bool unlocked) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (saving_ || changes_ == saved_) return;
  if (!unlocked) {
    try_when_unlocked_ = true;
    if (waiting_ == Unsaved::kRefused) {
      waiting_ = Unsaved::kForUnlock;  // locked since: unlocking it now does save
      Changed();
    }
    return;
  }
  if (!try_when_unlocked_) return;
  try_when_unlocked_ = false;
  StartSave();
  Changed();  // the waiting note goes with the save it starts
}

void ControlGrants::OnUnlockEvent() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // An unlock during a save is usually that save's: if it fails anyway, a second try would follow the refusal at once. A notice that arrives only after
  // such a save has failed still costs one more try (docs: Known limits).
  if (saving_) return;
  try_when_unlocked_ = true;
  Retry();
}

void ControlGrants::PlainWritten(bool ok) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  file_state_ = ok ? FileState::kFine : FileState::kNotSaved;
  if (!ok) LOG(ERROR) << "Crescent control: the grants file could not be written";
  Changed();
}

std::string ControlGrants::FileNote() const {
  static constexpr std::string_view kDroppedUnread =
      "The list saved before was never read, so what you removed took the whole list with it: whatever else it held has to be allowed again.";
  if (waiting_ != Unsaved::kNotWaiting) {
    std::string note = waiting_ == Unsaved::kForUnlock
                           ? "A change is not saved yet: your login keychain is locked. Unlock your login keychain and Crescent saves it."
                           : "A change is not saved yet: Crescent was not let use its key. It is saved with your next change.";
    note += " ";
    if (dropped_unread_) {
      note += kDroppedUnread;
      note += " If you quit before it is saved, what you allowed since is lost too.";
    } else if (removal_ > saved_) {
      note += "What you removed stays removed. If you quit before it is saved, everything you had always allowed is lost and has to be allowed again.";
    } else {
      note += "If you quit before it is saved, you are asked for it again.";
    }
    return note;
  }
  switch (file_state_) {
    case FileState::kBad:
      return "The list of what is always allowed could not be read: it was changed, or it was not made by this Crescent for this data folder. Nothing in it "
             "is allowed. The next Always allow writes a new list.";
    case FileState::kForeign:
      return "The Keychain item that locks the list of what is always allowed is not one this Crescent made: another program may have changed it, or this copy "
             "of Crescent was rebuilt. Crescent did not read it, and nothing in the list is allowed. The next Always allow makes a new item and a new "
             "list. If macOS asks for your password about “Crescent Control Grants” and you did not expect it, choose Deny.";
    case FileState::kOld:
      return "The list of what is always allowed is older than the last change: an earlier copy was put back, or Crescent stopped while saving it. Nothing in "
             "it is allowed. The next Always allow writes a new list.";
    case FileState::kLocked:
      return "The list of what is always allowed is locked: the system did not give Crescent its key, so nothing in it is allowed. Unlock your login keychain "
             "and restart Crescent. If macOS keeps refusing, delete “Crescent Control Grants” in Keychain Access.";
    case FileState::kNotSaved:
      return key_store_ ? "The last change could not be saved, so the saved list is not used again: what is allowed now lasts until you quit, and you will be "
                          "asked after that."
                        : "The last change could not be saved: it lasts until you quit.";
    case FileState::kFine:
      break;
  }
  if (dropped_unread_) return std::string(kDroppedUnread);
  if (key_store_.memory_only) {
    return "This copy of Crescent was started with --use-mock-keychain, so what is always allowed is not saved: it lasts until you quit.";
  }
  if (key_store_) return std::string();
  return "The list of what is always allowed is a file that only your account can open. It is not sealed here: any program you run could edit it and allow "
         "itself.";
}

base::CallbackListSubscription ControlGrants::Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

}  // namespace crescent
