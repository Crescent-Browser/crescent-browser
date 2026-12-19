// Copyright 2026 Crescent Authors. MIT License.
// The grants of one data folder in the running browser (docs/plans/v0.2/cli-and-agents.md, section 2.6): the rules (native/core/control/grants.h) and the file
// the "always" grants are kept in, "<user data dir>/Crescent Control/grants".
//
// On macOS the file is sealed under a key of its own (native/core/control/grants_file.h), which is never in the file: the browser keeps it in its own item of
// the person's Keychain (control_grants_keychain.h), since a plain file could be edited by the very script it limits. A file that does not open is treated as
// empty, and Settings says so. On Linux there is no store that keeps a secret from another program of the same person, so the file is plain text that only
// their account can open, and Settings says that a program they run could edit it.
//
// Only the person writes it: the prompt's answer and Settings › Advanced › Scripts, both through this class, which takes who is acting. No verb and no message
// of the control channel reaches a change. UI thread; the file is read and written on the sequence it is given, and the key on a sequence of its own, since the
// system may hold that call while it asks the person.
#ifndef CRESCENT_CONTROL_GRANTS_H_
#define CRESCENT_CONTROL_GRANTS_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "native/core/control/grants.h"
#include "native/core/control/grants_file.h"
#include "native/core/control/server_files.h"

namespace crescent {

inline constexpr char kGrantsFileName[] = "grants";

// Where the system keeps the key of one data folder's grants file. Both calls run on a sequence that may block. Empty where the system keeps none for Crescent
// (Linux): the file is then plain text.
struct GrantsKeyStore {
  struct Found {
    enum class State {
      kFound,
      kAbsent,  // there is none, or what is there is not one
      kLocked,  // the system did not give it
    };
    State state = State::kLocked;
    control::GrantsKey key;
  };

  GrantsKeyStore();
  GrantsKeyStore(const GrantsKeyStore&);
  GrantsKeyStore& operator=(const GrantsKeyStore&);
  ~GrantsKeyStore();
  explicit operator bool() const { return !read.is_null(); }

  base::RepeatingCallback<Found()> read;
  // Keeps `key` in place of whatever is kept. False when it could not.
  base::RepeatingCallback<bool(const control::GrantsKey& key)> write;
};

class ControlGrants {
 public:
  using Settled = std::vector<control::GrantGate::Settled>;

  ControlGrants(base::FilePath control_folder, GrantsKeyStore key_store, scoped_refptr<base::SequencedTaskRunner> file_runner);
  ControlGrants(const ControlGrants&) = delete;
  ControlGrants& operator=(const ControlGrants&) = delete;
  ~ControlGrants();

  // Reads the stored grants, once. The key is asked for only when there is a file.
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
  // The channel closed: what was not to outlast it goes (GrantGate::CloseAll).
  void CloseAll();

  // What Settings says about the file; empty when there is nothing to say.
  std::string FileNote() const;

  void SetSettledCallback(base::RepeatingCallback<void(Settled)> callback) { settled_ = std::move(callback); }
  // Told after anything Settings shows has changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

 private:
  enum class FileState { kFine, kBad, kOld, kLocked, kNotSaved };

  // What reading the file gave, and its bytes.
  using FileRead = std::pair<control::PrivateRead, std::string>;

  void OnFile(FileRead file);
  void OnKeyForReading(std::string bytes, GrantsKeyStore::Found found);
  // Takes what a sealed file holds into the gate, beside what is there.
  void Use(const std::string& bytes);
  void Take(const std::string& table);
  void Loaded();
  // Writes the stored grants.
  void Save();
  void OnKeyForWriting(GrantsKeyStore::Found found);
  void OnNewKey(const control::GrantsKey& key, bool kept);
  void OnFileBeforeWriting(FileRead file);
  void WriteSealed();
  // Has the system keep the key with its new number.
  void KeepNumber(const control::GrantsKey& key);
  void OnSealedWritten(const control::GrantsKey& key, bool ok);
  void Written(bool ok);
  void Changed() { changed_.Notify(); }

  const base::FilePath folder_;
  // The data folder, which a sealed file is tied to.
  const std::string data_folder_;
  const GrantsKeyStore key_store_;
  const scoped_refptr<base::SequencedTaskRunner> file_runner_;
  const scoped_refptr<base::SequencedTaskRunner> key_runner_;

  control::GrantGate gate_;
  // Once the system has given it, or taken the one made here. Its number is that of the newest file written or opened.
  std::optional<control::GrantsKey> key_;
  bool getting_key_ = false;
  bool loading_ = false;
  bool loaded_ = false;
  FileState file_state_ = FileState::kFine;
  std::vector<base::OnceClosure> waiting_for_load_;
  base::RepeatingCallback<void(Settled)> settled_;
  base::RepeatingClosureList changed_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlGrants> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_GRANTS_H_
