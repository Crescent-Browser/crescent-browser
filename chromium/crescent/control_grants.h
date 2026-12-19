// Copyright 2026 Crescent Authors. MIT License.
// The grants of one data folder in the running browser (docs/plans/v0.2/cli-and-agents.md, section 2.6): the rules (native/core/control/grants.h) and the file
// the "always" grants are kept in, "<user data dir>/Crescent Control/grants". The file is a sealed store (sync_sealed_store.h) whose key the operating system
// keeps, since a plain file could be edited by the very script it limits. One that does not open is treated as empty, and Settings says so. On Linux without a
// secret service there is no key to keep, so the file is plain text that only the person can read, and Settings says that too.
//
// Only the person writes it: the prompt's answer and Settings › Advanced › Scripts, both through this class, which takes who is acting. No verb and no message
// of the control channel reaches a change. UI thread; the file is read and written on the sequence it is given.
#ifndef CRESCENT_CONTROL_GRANTS_H_
#define CRESCENT_CONTROL_GRANTS_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "native/core/control/grants.h"

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {

inline constexpr char kGrantsFileName[] = "grants";

// What reading the file gave.
struct GrantsFileRead {
  enum class State {
    kAbsent,  // there is none
    kRead,    // `text` is the stored table
    kBad,     // it does not open: changed, damaged, or sealed with another key
    kLocked,  // the system did not give the key, so it was not looked at
  };
  State state = State::kAbsent;
  std::string text;
  bool plain = false;  // the file is not sealed here
};

class ControlGrants {
 public:
  using Encryptor = scoped_refptr<os_crypt_async::Encryptor>;
  // Hands over the key that seals. `person_waiting`: a person has just asked for something, so a Keychain that refused the browser may be asked again
  // (keychain_retry.h).
  using GetEncryptor = base::RepeatingCallback<void(bool person_waiting, base::OnceCallback<void(Encryptor)>)>;
  using Settled = std::vector<control::GrantGate::Settled>;

  // `plain_for_testing` takes the path of a Linux without a secret service.
  ControlGrants(base::FilePath control_folder,
                GetEncryptor get_encryptor,
                scoped_refptr<base::SequencedTaskRunner> file_runner,
                bool plain_for_testing = false);
  ControlGrants(const ControlGrants&) = delete;
  ControlGrants& operator=(const ControlGrants&) = delete;
  ~ControlGrants();

  // Reads the stored grants, once.
  void Load();
  bool loaded() const { return loaded_; }
  // Runs `done` when they have been read: at once if they have.
  void WhenLoaded(base::OnceClosure done);

  // The rules, for what changes no file: asking, waiting, a connection that closes, and reading what is granted.
  control::GrantGate& gate() { return gate_; }
  const control::GrantGate& gate() const { return gate_; }

  // The person's acts. Each does nothing for an actor that is not the person.
  Settled Answer(const command::Actor& by, uint64_t ticket, control::PromptChoice choice, int64_t now_ms);
  bool Remove(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile);
  // Settings' Allow of something refused. The requests it lets go are told to the settled callback.
  bool AllowRefused(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile);

  // What Settings says about the file; empty when there is nothing to say.
  std::string FileNote() const;

  void SetSettledCallback(base::RepeatingCallback<void(Settled)> callback) { settled_ = std::move(callback); }
  // Told after anything Settings shows has changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

 private:
  enum class FileState { kFine, kBad, kLocked, kNotSaved };

  void Looked(bool exists);
  void WithEncryptor(bool person_waiting, base::OnceCallback<void(Encryptor)> task);
  void Read(Encryptor encryptor);
  void OnRead(GrantsFileRead read);
  void Loaded();
  // Writes the stored grants.
  void Save();
  void Write(Encryptor encryptor);
  void ReadBeforeWriting(Encryptor encryptor, GrantsFileRead read);
  void WriteNow(Encryptor encryptor);
  void Written(bool ok);
  void Changed() { changed_.Notify(); }

  const base::FilePath path_;
  const GetEncryptor get_encryptor_;
  const scoped_refptr<base::SequencedTaskRunner> file_runner_;
  const bool plain_for_testing_;

  control::GrantGate gate_;
  bool loading_ = false;
  bool loaded_ = false;
  bool plain_ = false;
  FileState file_state_ = FileState::kFine;
  std::vector<base::OnceClosure> waiting_for_load_;
  base::RepeatingCallback<void(Settled)> settled_;
  base::RepeatingClosureList changed_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlGrants> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_GRANTS_H_
