// Copyright 2026 Crescent Authors. MIT License.
// What a person approved, kept where only this computer reads it (docs/plans/v0.2/themes-boosts-mods.md, B5): <data folder>/Crescent Sync/code-trust, a store of the sync
// sealed store's kind (sync_sealed_store.h), one record for each item under "<kind>.<id>" in the space "trust", the value sealed by the operating system's key so that a program
// that can read the file reads nothing in it. It is never synced, never in the config folder, and a file that is copied from another computer holds records that cannot be opened here.
//
// The store is opened for each call and closed after it (SQLite holds the file exclusively), so nothing here keeps a lock between two clicks. Every call may block: the caller
// is on a sequence that may. A record that cannot be opened is an error, never "no approval": the caller is told which, and an absent record is the only way to hear "never approved".
#ifndef CRESCENT_CODE_TRUST_STORE_H_
#define CRESCENT_CODE_TRUST_STORE_H_

#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include "components/os_crypt/async/common/encryptor.h"
#include <native/core/config/code_item.h>
#include <native/core/config/code_trust.h>

namespace crescent {

struct CodeTrustTestAccess;

// The space of the approvals in the sealed store, and the folder below the data folder that holds both the store and the quarantine.
inline constexpr char kCodeTrustSpace[] = "trust";
// The space of the records of approvals that are under way (config::TrustTransaction), beside the approvals.
inline constexpr char kCodeTrustTxnSpace[] = "trust-txn";

struct TrustLookup {
  enum class Kind {
    kPresent,  // `record`
    kAbsent,   // never approved
    kError,    // the store or the record cannot be read: nothing is known
  };
  Kind kind = Kind::kError;
  config::TrustRecord record;  // kPresent
  std::string error;           // kError, one sentence
  TrustLookup();
  TrustLookup(const TrustLookup&);
  TrustLookup& operator=(const TrustLookup&);
  ~TrustLookup();
};

struct TrustListing {
  std::vector<std::pair<std::string, config::TrustRecord>> records;  // by "<kind>.<id>"
  bool whole = false;       // false: the store could not be read to its end, and `records` may lack some
  std::string error;
  TrustListing();
  TrustListing(const TrustListing&);
  TrustListing& operator=(const TrustListing&);
  ~TrustListing();
};

struct TransactionLookup {
  enum class Kind { kPresent, kAbsent, kError };
  Kind kind = Kind::kError;
  config::TrustTransaction transaction;  // kPresent
  std::string error;                     // kError, one sentence
  TransactionLookup();
  TransactionLookup(const TransactionLookup&);
  TransactionLookup& operator=(const TransactionLookup&);
  ~TransactionLookup();
};
struct TransactionListing {
  std::vector<config::TrustTransaction> transactions;
  bool whole = false;  // false: the store could not be read to its end, and `transactions` may lack some
  std::string error;
  TransactionListing();
  TransactionListing(const TransactionListing&);
  TransactionListing& operator=(const TransactionListing&);
  ~TransactionListing();
};

class CodeTrustStore {
 public:
  // `data_folder` is the browser's user data folder; `encryptor` is the one the sync keys are sealed with.
  CodeTrustStore(base::FilePath data_folder, scoped_refptr<const os_crypt_async::Encryptor> encryptor);
  CodeTrustStore(const CodeTrustStore&) = delete;
  CodeTrustStore& operator=(const CodeTrustStore&) = delete;
  ~CodeTrustStore();

  // <data folder>/Crescent Sync/code-trust
  base::FilePath StorePath() const;

  TrustLookup Get(config::CodeKind kind, const std::string& id);
  TrustListing List();
  // The sealing key is there: an approval written now can be sealed. A store that cannot seal refuses every Put, so this is the question to ask before anything else is done for one.
  bool CanSeal() const;
  // Takes the record away (the undo of a Put whose approval did not go through). True when it is gone or was never there. A store that is not there is not made for it.
  bool Delete(config::CodeKind kind, const std::string& id, std::string* error);
  // The record of an approval under way for an item (written before anything in the config folder changes, removed when the approval ends). An error is never "none": the
  // caller does nothing to the config folder for an item whose record it cannot read.
  TransactionLookup GetTransaction(config::CodeKind kind, const std::string& id);
  TransactionListing ListTransactions();
  bool PutTransaction(const config::TrustTransaction& transaction, std::string* error);
  bool DeleteTransaction(config::CodeKind kind, const std::string& id, std::string* error);
  // Writes the record (kind, id from the arguments) in one transaction. False, with `error` set, when nothing was written.
  bool Put(config::CodeKind kind, const std::string& id, const config::TrustRecord& record, std::string* error);

 private:
  friend struct CodeTrustTestAccess;
  // Set only by the smoke (CodeTrustTestAccess, in a source set that only test targets use): PutTransaction fails, as a store that reads and seals and cannot write would.
  // The store's own opening sets its file's mode, so a mode on the file is no way to make a write fail.
  static bool fail_transaction_writes_for_testing_;

  base::FilePath data_folder_;
  scoped_refptr<const os_crypt_async::Encryptor> encryptor_;
};

}  // namespace crescent

#endif  // CRESCENT_CODE_TRUST_STORE_H_
