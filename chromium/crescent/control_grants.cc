// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_grants.h"

#include <stdlib.h>
#include <unistd.h>

#include <array>
#include <optional>
#include <string_view>
#include <utility>

#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/string_view_util.h"
#include "base/strings/stringprintf.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include "native/core/control/server_files.h"
#include "native/core/fs/fs.h"
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {

namespace {

// Where the table sits in the store.
constexpr char kSpace[] = "grants";
constexpr std::array<uint8_t, 5> kKey = {'t', 'a', 'b', 'l', 'e'};
// Far over what the table may be (capabilities.cc).
constexpr size_t kMaxPlainFile = size_t{2} << 20;
constexpr std::string_view kDatabaseStart = "SQLite format 3";
// SyncSealedStore's data key: AES-256 (sync_sealed_store.cc), stored as one version byte and what the system sealed.
constexpr size_t kDataKeyBytes = 32;

// "2026-12-13T09:20:11Z"
std::string Now() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d-%02d-%02dT%02d:%02d:%02dZ", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
}

// Whether the file is kept unsealed: a Linux without a secret service, where Chromium seals with a key that is written in its source (its "v10"), which would
// protect nothing from a program of the person's.
bool KeptPlain(const os_crypt_async::Encryptor* encryptor, bool plain_for_testing) {
  if (plain_for_testing) return true;
#if BUILDFLAG(IS_LINUX)
  if (!encryptor || !encryptor->IsEncryptionAvailable()) return true;
  const std::optional<std::vector<uint8_t>> probe = encryptor->EncryptString("crescent");
  return !probe || base::as_string_view(*probe).starts_with("v10");
#else
  return false;
#endif
}

void DeleteLogsOf(const base::FilePath& file) {
  for (const char* suffix : {"-wal", "-shm", "-journal"}) base::DeleteFile(base::FilePath(file.value() + suffix));
}

GrantsFileRead ReadGrants(const base::FilePath& path, ControlGrants::Encryptor encryptor, bool plain_for_testing) {
  using State = GrantsFileRead::State;
  GrantsFileRead read;
  read.plain = KeptPlain(encryptor.get(), plain_for_testing);
  if (!base::PathExists(path)) return read;
  read.state = State::kBad;
  if (read.plain) {
    std::string text;
    if (crescent::fs::ReadOwnRegularFile(path.value(), kMaxPlainFile, &text) != crescent::fs::ReadOutcome::kOk) return read;
    if (text.starts_with(kDatabaseStart)) {
      read.state = State::kLocked;  // a sealed file, and the secret service is away
      return read;
    }
    read.text = std::move(text);
    read.state = State::kRead;
    return read;
  }
  // Without the key in both directions the file is left alone: a Keychain that refused the browser may give it later, and a new file would lose the old one.
  if (!encryptor || !encryptor->IsEncryptionAvailable() || !encryptor->IsDecryptionAvailable()) {
    read.state = State::kLocked;
    return read;
  }
  SyncSqliteStore file;
  if (!file.Open(path)) return read;
  sync::providers::OpenSslCrypto crypto;
  // A data key the system sealed is longer than the key. Chromium may hand back bytes it did not seal as they are, so a stored key of its own length could
  // be one a program wrote in the clear: refused.
  const crescent_store* inner = file.table();
  crescent_buffer data_key = {};
  if (inner->get(inner->user, SyncSealedStore::kKeySpace, base::as_byte_span(std::string_view(SyncSealedStore::kKeyName)).data(),
                 std::string_view(SyncSealedStore::kKeyName).size(), &data_key) != 0 ||
      !data_key.data) {
    return read;
  }
  const bool sealed_key = data_key.size > kDataKeyBytes + 1;
  free(data_key.data);
  if (!sealed_key) return read;
  SyncSealedStore sealed(inner, crypto.table(), std::move(encryptor), {kSpace});
  const crescent_store* store = sealed.table();
  crescent_buffer value = {};
  // Every file the browser wrote holds the table, so one without it is not the browser's.
  if (store->get(store->user, kSpace, kKey.data(), kKey.size(), &value) != 0 || !value.data) return read;
  // SAFETY: the store hands out (pointer, length) of a buffer it allocated.
  read.text = std::string(base::as_string_view(UNSAFE_BUFFERS(base::span<const uint8_t>(value.data, value.size))));
  free(value.data);
  read.state = State::kRead;
  return read;
}

// The whole file or nothing: a new one takes the old one's place.
bool WriteGrants(const base::FilePath& path, ControlGrants::Encryptor encryptor, const std::string& text, bool plain_for_testing) {
  std::string why;
  if (text.empty() || !control::MakePrivateFolder(path.DirName().value(), geteuid(), &why)) return false;
  if (KeptPlain(encryptor.get(), plain_for_testing)) {
    if (!control::WritePrivateFile(path.value(), text, &why)) return false;
    DeleteLogsOf(path);
    return true;
  }
  if (!encryptor || !encryptor->IsEncryptionAvailable()) return false;
  const base::FilePath fresh = path.AddExtensionASCII("new");
  base::DeleteFile(fresh);
  DeleteLogsOf(fresh);
  {
    SyncSqliteStore file;
    if (!file.Open(fresh)) return false;
    sync::providers::OpenSslCrypto crypto;
    SyncSealedStore sealed(file.table(), crypto.table(), std::move(encryptor), {kSpace});
    const crescent_store* store = sealed.table();
    if (store->begin(store->user) != 0) return false;
    const base::span<const uint8_t> bytes = base::as_byte_span(text);
    if (store->put(store->user, kSpace, kKey.data(), kKey.size(), bytes.data(), bytes.size()) != 0 || store->commit(store->user) != 0) {
      store->rollback(store->user);
      return false;
    }
    if (!file.TruncateLog()) return false;
  }
  DeleteLogsOf(fresh);
  DeleteLogsOf(path);  // a log of the old file would be applied to the new one
  return base::ReplaceFile(fresh, path, nullptr);
}

}  // namespace

ControlGrants::ControlGrants(base::FilePath control_folder,
                             GetEncryptor get_encryptor,
                             scoped_refptr<base::SequencedTaskRunner> file_runner,
                             bool plain_for_testing)
    : path_(control_folder.AppendASCII(kGrantsFileName)),
      get_encryptor_(std::move(get_encryptor)),
      file_runner_(std::move(file_runner)),
      plain_for_testing_(plain_for_testing) {}

ControlGrants::~ControlGrants() = default;

void ControlGrants::Load() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (loading_ || loaded_) return;
  loading_ = true;
  file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&base::PathExists, path_), base::BindOnce(&ControlGrants::Looked, weak_.GetWeakPtr()));
}

void ControlGrants::Looked(bool exists) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // No file, no key asked for. Linux asks anyway, so that Settings can say how a file would be kept.
  if (!exists && !BUILDFLAG(IS_LINUX) && !plain_for_testing_) return Loaded();
  WithEncryptor(/*person_waiting=*/false, base::BindOnce(&ControlGrants::Read, weak_.GetWeakPtr()));
}

void ControlGrants::WithEncryptor(bool person_waiting, base::OnceCallback<void(Encryptor)> task) {
  if (!get_encryptor_) return std::move(task).Run(nullptr);
  get_encryptor_.Run(person_waiting, std::move(task));
}

void ControlGrants::Read(Encryptor encryptor) {
  file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadGrants, path_, std::move(encryptor), plain_for_testing_),
                                           base::BindOnce(&ControlGrants::OnRead, weak_.GetWeakPtr()));
}

void ControlGrants::OnRead(GrantsFileRead read) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  plain_ = read.plain;
  if (read.state == GrantsFileRead::State::kRead) {
    if (std::optional<control::GrantTable> table = control::GrantTable::Parse(read.text)) {
      gate_.SetStored(std::move(*table));
    } else {
      file_state_ = FileState::kBad;
    }
  } else if (read.state == GrantsFileRead::State::kBad) {
    file_state_ = FileState::kBad;
  } else if (read.state == GrantsFileRead::State::kLocked) {
    file_state_ = FileState::kLocked;
  }
  if (file_state_ == FileState::kBad) LOG(WARNING) << "Crescent control: the grants file does not open; nothing it holds is used";
  Loaded();
}

void ControlGrants::Loaded() {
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

ControlGrants::Settled ControlGrants::Answer(const command::Actor& by, uint64_t ticket, control::PromptChoice choice, int64_t now_ms) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  Settled settled = gate_.Answer(by, ticket, choice, now_ms, Now());
  if (gate_.stored().Serialize() != before) Save();
  Changed();
  return settled;
}

bool ControlGrants::Remove(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  if (!gate_.Remove(by, actor, capability, profile)) return false;
  if (gate_.stored().Serialize() != before) Save();
  Changed();
  return true;
}

bool ControlGrants::AllowRefused(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string before = gate_.stored().Serialize();
  std::optional<Settled> settled = gate_.AllowRefused(by, actor, capability, profile, Now());
  if (!settled) return false;
  if (gate_.stored().Serialize() != before) Save();
  Changed();
  if (settled_) settled_.Run(std::move(*settled));
  return true;
}

void ControlGrants::Save() {
  // Before the file has been read, writing would lose what it holds. Nothing can ask for a change that early: the prompt and Settings wait for the read.
  if (!loaded_) return;
  WithEncryptor(/*person_waiting=*/true, base::BindOnce(&ControlGrants::Write, weak_.GetWeakPtr()));
}

void ControlGrants::Write(Encryptor encryptor) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A file that was never opened for want of the key is read first, so that what it holds is not written over.
  if (file_state_ == FileState::kLocked) {
    file_runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadGrants, path_, encryptor, plain_for_testing_),
                                             base::BindOnce(&ControlGrants::ReadBeforeWriting, weak_.GetWeakPtr(), encryptor));
    return;
  }
  WriteNow(std::move(encryptor));
}

void ControlGrants::ReadBeforeWriting(Encryptor encryptor, GrantsFileRead read) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (read.state == GrantsFileRead::State::kLocked) return Changed();  // still locked: the file is left as it is
  if (read.state == GrantsFileRead::State::kRead) {
    if (const std::optional<control::GrantTable> table = control::GrantTable::Parse(read.text)) {
      control::GrantTable both = gate_.stored();
      const command::Actor person{command::ActorType::kUser, "settings"};
      for (const control::Grant& grant : table->grants()) both.Add(person, grant);
      gate_.SetStored(std::move(both));
    }
  }
  file_state_ = FileState::kFine;
  WriteNow(std::move(encryptor));
}

void ControlGrants::WriteNow(Encryptor encryptor) {
  plain_ = KeptPlain(encryptor.get(), plain_for_testing_);
  file_runner_->PostTaskAndReplyWithResult(FROM_HERE,
                                           base::BindOnce(&WriteGrants, path_, std::move(encryptor), gate_.stored().Serialize(), plain_for_testing_),
                                           base::BindOnce(&ControlGrants::Written, weak_.GetWeakPtr()));
}

void ControlGrants::Written(bool ok) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  file_state_ = ok ? FileState::kFine : FileState::kNotSaved;
  if (!ok) LOG(ERROR) << "Crescent control: the grants file could not be written";
  Changed();
}

std::string ControlGrants::FileNote() const {
  switch (file_state_) {
    case FileState::kBad:
      return "The list of what is always allowed could not be read: it was changed, or another Crescent wrote it. Nothing in it is allowed. The next "
             "Always allow writes a new list.";
    case FileState::kLocked:
      return "The list of what is always allowed is locked: the system did not give Crescent its key. Nothing in it is allowed until it does.";
    case FileState::kNotSaved:
      return "The last change could not be saved: it lasts until you quit.";
    case FileState::kFine:
      break;
  }
  if (!plain_) return std::string();
  return "No secret service is running, so the list of what is always allowed is a file that only you can read, unsealed. Another program of yours could "
         "edit it.";
}

base::CallbackListSubscription ControlGrants::Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

}  // namespace crescent
