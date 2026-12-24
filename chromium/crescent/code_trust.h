// Copyright 2026 Crescent Authors. MIT License.
// The code trust path in the browser (docs/plans/v0.2/themes-boosts-mods.md, B5): code that came from elsewhere waits in quarantine (native/core/config/code_quarantine.h) until a
// person approves it in Crescent's own window, and an approval copies exactly the files that were hashed into the config folder and writes the record down in the sealed store
// (code_trust_store.h). Everything here blocks; the caller is on a sequence that may. No UI here: the prompt is code_trust_prompt.h.
//
// Who can approve. `Approve` takes an `ApprovalClick`, a value that only the prompt's button and the smoke's own access struct can make (its constructor is private, and it cannot
// be copied). No control verb, command, hook, script, mod or file of the config folder has one, and none of them reaches this class: nothing outside the browser's own views calls it.
// A person's decision is therefore the only path from quarantine to the config folder, and the types say so where a test cannot.
#ifndef CRESCENT_CODE_TRUST_H_
#define CRESCENT_CODE_TRUST_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/code_trust_store.h"
#include <native/core/config/code_quarantine.h>
#include <native/core/config/code_trust.h>

namespace crescent {

class CodeTrustPromptView;
struct CodeTrustTestAccess;

// One person's click on Approve. Made by the prompt when its button is pressed (after the half second of guard it has for every button that grants anything), and by nothing else.
class ApprovalClick {
 public:
  ApprovalClick(ApprovalClick&& other) noexcept;
  ApprovalClick& operator=(ApprovalClick&& other) noexcept;
  ApprovalClick(const ApprovalClick&) = delete;
  ApprovalClick& operator=(const ApprovalClick&) = delete;
  ~ApprovalClick();
  bool valid() const { return valid_; }

 private:
  friend class CodeTrustPromptView;
  friend struct CodeTrustTestAccess;
  ApprovalClick();
  bool valid_ = true;
};

// What Describe says, for the prompt: the view, and what it is about.
struct CodeDescription {
  bool ok = false;
  std::string error;  // when not ok, one sentence
  config::CodeKind kind = config::CodeKind::kMod;
  std::string id;
  std::string hash;
  config::CodeOrigin origin;  // where the view says it came from: the approval is bound to it
  config::ApprovalView view;
  CodeDescription();
  CodeDescription(const CodeDescription&);
  CodeDescription& operator=(const CodeDescription&);
  ~CodeDescription();
};

// What was found and done about approvals that were under way (see CodeTrust::RecoverTransactions).
struct CodeRecovery {
  size_t committed = 0;    // the new files were in place: the approval is recorded now
  size_t rolled_back = 0;  // they were not: the old copy is as it was
  std::vector<std::string> stuck_mods;  // ids of mods whose approval could not be settled: they stay off until it is
  bool whole = true;  // every record of an approval that was under way could be read: only then does a mod that is not in `stuck_mods` count as settled
  std::vector<std::string> problems;  // sentences: what could not be settled, and the paths a person has to look at
  CodeRecovery();
  CodeRecovery(const CodeRecovery&);
  CodeRecovery& operator=(const CodeRecovery&);
  ~CodeRecovery();
};

// What Prepare read: the version, whole, from quarantine. Reading and hashing take time and are done off the sequence that installs; Finish does the rest. Made by Prepare only.
class PreparedApproval {
 public:
  PreparedApproval();
  PreparedApproval(const PreparedApproval&);
  PreparedApproval& operator=(const PreparedApproval&);
  PreparedApproval(PreparedApproval&&) noexcept;
  PreparedApproval& operator=(PreparedApproval&&) noexcept;
  ~PreparedApproval();
  bool ok() const { return ok_; }
  const std::string& error() const { return error_; }
  // The bytes of one file of the version that was read, which are the bytes Finish installs; none when it has no such file.
  std::optional<std::string> File(std::string_view path) const;

 private:
  friend class CodeTrust;
  bool ok_ = false;
  bool origin_changed_ = false;
  std::string error_;
  config::CodeKind kind_ = config::CodeKind::kMod;
  std::string id_;
  config::QuarantinedItem read_;
};

class CodeTrust {
 public:
  // What the config folder holds for an item, as the trust store has it.
  enum class State {
    kNotApproved,  // no approval: from here, or never from elsewhere
    kApproved,     // the files there are the approved ones
    kLocal,        // there was an approval and the files were changed since: the person's own, with the rules of local code
    kUnknown,      // the trust store cannot be read
  };

  CodeTrust(base::FilePath data_folder, base::FilePath config_folder, scoped_refptr<const os_crypt_async::Encryptor> encryptor);
  CodeTrust(const CodeTrust&) = delete;
  CodeTrust& operator=(const CodeTrust&) = delete;
  ~CodeTrust();

  // The one transport of this version: a local folder. What is in it is read, checked and put in quarantine; nothing reaches the config folder. Refused when the approvals
  // cannot be read (the versions that are approved must not be evicted).
  config::QuarantinePut PutFolder(config::CodeKind kind, const std::string& id, const std::string& source, base::Time now);
  // The same for a folder the browser fetched (a git clone, mods_add.h): `source` is that temporary folder, and `origin` says where it came from. The same refusals.
  config::QuarantinePut PutFetched(config::CodeKind kind, const std::string& id, const std::string& source, config::CodeOrigin origin, base::Time now);
  // The same for one item of a `.crescent-bundle` file (config/bundle.h): `source` is a private folder with the files of a BundleReview, `file_name` is the shared file's name
  // and `expected_hash` is BundleReview::hash. Refused, with nothing changed, when the files are others, or when a version that waits would have to go to make room.
  config::QuarantinePut PutFromSharedFile(config::CodeKind kind, const std::string& id, const std::string& source, const std::string& file_name, const std::string& expected_hash,
                                          base::Time now);

  // What is waiting for a person: every version in quarantine that is not the approved one.
  config::WaitingVersions Waiting();

  // What the prompt shows for one version in quarantine.
  CodeDescription Describe(config::CodeKind kind, const std::string& id, const std::string& hash);

  // Approves the version `hash` of the item, and the origin `shown` with it (another origin is refused with `origin_changed`), in two parts so that the slow one can be done anywhere.
  //   Prepare: the click is a person's, the version is read from quarantine and built again (reading and hashing). It changes nothing and does not touch the trust store.
  //   Finish: (on the config service's file sequence) first what an earlier approval of this item left is settled from its record; then the key that seals has to be there, a
  //   transaction record naming the two random names the install will use is written, sealed; then exactly the files are copied into the config folder (keeping what was
  //   there in config-backups/); then the destination is read back and equals the hash; and only then the approval becomes the one on record and the transaction record goes.
  //   When the install fails, what it did is undone from the record's own rules and the transaction record goes; when that cannot be done, the record stays and the next
  //   approval, or a listing, settles it. The item is not turned on by this: a mod stays off, a boost script and a script are on as any file there is.
  PreparedApproval Prepare(ApprovalClick click, config::CodeKind kind, const std::string& id, const std::string& hash, const config::CodeOrigin& shown);
  config::ApprovalOutcome Finish(PreparedApproval prepared, base::Time now);
  config::ApprovalOutcome Approve(ApprovalClick click, config::CodeKind kind, const std::string& id, const std::string& hash, const config::CodeOrigin& shown, base::Time now);

  // Settles every approval that was under way (a record in the store), from that record's names and from nothing else: the new files in place are recorded as approved, the
  // old copy is put back otherwise, and what cannot be settled is left as it is and named. A folder without a record is never touched. A listing does this, and Finish does it for
  // the item it is about.
  CodeRecovery RecoverTransactions();

  State StateOf(config::CodeKind kind, const std::string& id);

  CodeTrustStore& store() { return store_; }
  const base::FilePath& data_folder() const { return data_folder_; }
  const base::FilePath& config_folder() const { return config_folder_; }

 private:
  config::QuarantinePut Put(config::CodeKind kind, const std::string& id, const std::string& source, config::CodeOrigin origin, base::Time now,
                            const config::QuarantinePutRules& rules);
  config::ApprovalOutcome Install(PreparedApproval prepared, base::Time now);

  base::FilePath data_folder_;
  base::FilePath config_folder_;
  CodeTrustStore store_;
};

// For the smoke only: the one other way to make a click. Its one function is defined in code_trust_test_support.cc, a source set that only test targets depend on, so the browser
// has no code that makes a click without a button.
struct CodeTrustTestAccess {
  static ApprovalClick Click();
  // Makes the store refuse to write the record of an approval under way (and only that), as a store that can be read and can seal but not written to would.
  static void FailTransactionWrites(bool fail);
};

}  // namespace crescent

#endif  // CRESCENT_CODE_TRUST_H_
