// Copyright 2026 Crescent Authors. MIT License.
// The grants of one data folder in the running browser (docs/plans/v0.2/cli-and-agents.md, section 2.6): the rules (native/core/control/grants.h) and the file
// the "always" grants are kept in, "<user data dir>/Crescent Control/grants".
//
// On macOS the file is sealed under a key of its own (native/core/control/grants_file.h), which is never in the file: the browser keeps it in its own item of
// the person's login keychain (control_grants_keychain.h), since a plain file could be edited by the very script it limits. The item is used only while it is
// this Crescent's own (native/core/control/grants_item.h). A file that does not open is treated as empty, and Settings says so. With --use-mock-keychain
// nothing is kept on disk at all. On Linux there is no store that keeps a secret from another program of the same person, so the file is plain text that only
// their account can open, and Settings says that a program they run could edit it.
//
// Only the person writes it: the prompt's answer and Settings › Advanced › Scripts, both through this class, which takes who is acting. No verb and no message
// of the control channel reaches a change. UI thread; the file is read and written on the sequence it is given, and the key on a sequence of its own, since the
// system may hold that call while it asks the person. A sealed file is written on the key's sequence, straight after its number.
//
// A change is saved only when its number is with the system. Until then a removal has at least dropped the saved file, and the save is tried again when the
// keychain is unlocked: a copy of the old file that a program kept would otherwise be taken at the next start.
#ifndef CRESCENT_CONTROL_GRANTS_H_
#define CRESCENT_CONTROL_GRANTS_H_

#include <stdint.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "native/core/control/grants.h"
#include "native/core/control/grants_file.h"
#include "native/core/control/grants_item.h"
#include "native/core/control/server_files.h"

namespace crescent {

inline constexpr char kGrantsFileName[] = "grants";

// Where the system keeps the key of one data folder's grants file. The calls run on a sequence that may block. Empty where the system keeps none for Crescent
// (Linux): the file is then plain text.
struct GrantsKeyStore {
  using Found = control::GrantsKeyRead;

  GrantsKeyStore();
  GrantsKeyStore(const GrantsKeyStore&);
  GrantsKeyStore& operator=(const GrantsKeyStore&);
  ~GrantsKeyStore();
  explicit operator bool() const { return !read.is_null(); }

  // No file is read or written, and what is allowed lasts until quit: with --use-mock-keychain, where there is no key that a program could not know.
  bool memory_only = false;
  base::RepeatingCallback<Found()> read;
  // Keeps `key` in place of whatever is kept.
  base::RepeatingCallback<control::GrantsKeyWrite(const control::GrantsKey& key)> write;
  // Drops what is kept, so that no file opens with it.
  base::RepeatingCallback<void()> forget;
  // Whether the key can be had without the system asking the person. Asks nothing itself.
  base::RepeatingCallback<bool()> unlocked;
  // Runs the closure, on the caller's sequence, each time the item's keychain is unlocked, until the returned one is destroyed. Null where there is no such
  // notice.
  base::RepeatingCallback<base::ScopedClosureRunner(base::RepeatingClosure unlocked)> watch_unlock;
  // How often a save that waits for the keychain looks whether it has been unlocked.
  base::TimeDelta retry_every = base::Seconds(30);
};

// The store over the system's item of one data folder (native/core/control/grants_item.h has its rules). `item` and `owner`, this copy of Crescent as the
// system names it, are asked for on the sequence that uses them.
GrantsKeyStore ItemGrantsKeys(base::RepeatingCallback<std::unique_ptr<control::GrantsItem>()> item, base::RepeatingCallback<control::ItemOwner()> owner);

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
  Settled Answer(const command::Actor& by,
                 uint64_t ticket,
                 control::PromptChoice choice,
                 int64_t now_ms,
                 control::SiteAccess access = control::SiteAccess::kAsAsked);
  // For a change made on the gate that Settings shows, such as a page session's grant that ended.
  void NotifyChanged() { Changed(); }
  bool Remove(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile);
  // Settings' Allow of something refused. The requests it lets go are told to the settled callback.
  bool AllowRefused(const command::Actor& by, const std::string& actor, const std::string& capability, const std::string& profile);
  // The channel closed: what was not to outlast it goes (GrantGate::CloseAll).
  void CloseAll();

  // What Settings says about the file; empty when there is nothing to say.
  std::string FileNote() const;
  // False where nothing is written down, so that what is "always" allowed lasts until quit.
  bool saves() const { return !key_store_.memory_only; }

  void SetSettledCallback(base::RepeatingCallback<void(Settled)> callback) { settled_ = std::move(callback); }
  // Told after anything Settings shows has changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

 private:
  enum class FileState {
    kFine,
    kBad,      // it does not open
    kForeign,  // the system's item is not this Crescent's
    kOld,      // it is older than the number
    kLocked,   // the system did not give the key when it was read
    kNotSaved,
  };

  // What reading the file gave, and its bytes.
  using FileRead = std::pair<control::PrivateRead, std::string>;

  void OnFile(FileRead file);
  void OnKeyForReading(std::string bytes, GrantsKeyStore::Found found);
  // Takes what a sealed file holds into the gate, beside what is there.
  void Use(const control::GrantsKey& key, const std::string& bytes);
  void Take(const std::string& table);
  void Loaded();
  // Writes the stored grants. `removed`: the change took something away.
  void Save(bool removed);
  // Saves the changes not yet saved, one save at a time.
  void StartSave();
  void AskKeyForWriting();
  // `unlocked`: when the key was not given, whether the keychain was unlocked just then.
  void OnKeyForWriting(GrantsKeyStore::Found found, bool unlocked);
  // `removal`: the last removal when the read was asked for.
  void OnFileBeforeWriting(control::GrantsKey key, uint64_t removal, FileRead file);
  // Has the system keep `key` with the next number, then writes the file sealed under it.
  void WriteSealed(control::GrantsKey key);
  // How a save ended. `change` is the last one it holds.
  enum class Saved { kWritten, kKeyNotKept, kFileNotWritten };
  void OnSaved(uint64_t change, Saved saved);
  // Drops the saved file and the key, so that nothing opens with them, and says that the change is not saved.
  void GiveUp(uint64_t change);
  // The system did not answer: tried again when the keychain is unlocked, unless it was unlocked and refused.
  void Wait(bool unlocked);
  void Retry();
  void OnUnlocked(bool unlocked);
  void OnUnlockEvent();
  void PlainWritten(bool ok);
  void Changed() { changed_.Notify(); }

  const base::FilePath folder_;
  // The data folder, which a sealed file is tied to.
  const std::string data_folder_;
  const GrantsKeyStore key_store_;
  const scoped_refptr<base::SequencedTaskRunner> file_runner_;
  const scoped_refptr<base::SequencedTaskRunner> key_runner_;

  control::GrantGate gate_;
  // The number of the newest file written or opened. The key itself is asked for again before each write, so that a replaced item is found.
  uint64_t generation_ = 0;
  // The person's changes to a sealed file, counted: all of them, the last that is saved, and the last that took something away.
  uint64_t changes_ = 0;
  uint64_t saved_ = 0;
  uint64_t removal_ = 0;
  bool saving_ = false;
  // Why a change is not saved and nothing is under way to save it.
  enum class Unsaved { kNotWaiting, kForUnlock, kRefused };
  Unsaved waiting_ = Unsaved::kNotWaiting;
  // Something was removed while the saved file had never been read, which deleted it.
  bool dropped_unread_ = false;
  // The keychain has been seen locked, or was just unlocked: one more try is owed. A save that fails while it is unlocked is not tried again and again, since
  // the system may ask the person each time.
  bool try_when_unlocked_ = false;
  base::RepeatingTimer retry_;
  base::ScopedClosureRunner watch_;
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
