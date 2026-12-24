// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/code_trust.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/config_history.h"
#include "crescent/config_sync_files.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include <native/core/fs/fs.h>

namespace crescent {
namespace {

// A site a boost may not claim whole: the registry's own names (co.uk, github.io), private ones too.
bool IsPublicSuffix(std::string_view host) {
  return net::registry_controlled_domains::HostIsRegistryIdentifier(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
}

// 16 random bytes as lower-case hex: the names an approval makes for its staged and parked copies.
std::string RandomHex() {
  return base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16)));
}

int64_t Seconds(base::Time time) {
  return (time - base::Time::UnixEpoch()).InSeconds();
}

std::vector<std::string> ApprovedKeys(const TrustListing& listing) {
  std::vector<std::string> keys;
  for (const auto& [item, record] : listing.records) {
    keys.push_back(config::QuarantineApprovedKey(item, record.hash));
  }
  return keys;
}

// What the config folder holds at an item's place, without following a link: nothing only when the system says so.
enum class There { kNothing, kSomething, kUnknown };
There ConfigPlace(const base::FilePath& config_folder, config::CodeKind kind, const std::string& id) {
  const std::string path = config_folder.AppendASCII(config::ConfigDestination(kind, id)).AsUTF8Unsafe();
  switch (fs::KindOf(path)) {
    case fs::PathKind::kAbsent:
      return There::kNothing;
    case fs::PathKind::kInaccessible:
      return There::kUnknown;
    case fs::PathKind::kFile:
    case fs::PathKind::kFolder:
    case fs::PathKind::kLink:
    case fs::PathKind::kOther:
      break;
  }
  return There::kSomething;
}

}  // namespace

ApprovalClick::ApprovalClick() = default;
ApprovalClick::ApprovalClick(ApprovalClick&& other) noexcept : valid_(other.valid_) {
  other.valid_ = false;
}
ApprovalClick& ApprovalClick::operator=(ApprovalClick&& other) noexcept {
  valid_ = other.valid_;
  other.valid_ = false;
  return *this;
}
ApprovalClick::~ApprovalClick() = default;

CodeRecovery::CodeRecovery() = default;
CodeRecovery::CodeRecovery(const CodeRecovery&) = default;
CodeRecovery& CodeRecovery::operator=(const CodeRecovery&) = default;
CodeRecovery::~CodeRecovery() = default;
PreparedApproval::PreparedApproval() = default;
PreparedApproval::PreparedApproval(const PreparedApproval&) = default;
PreparedApproval& PreparedApproval::operator=(const PreparedApproval&) = default;
PreparedApproval::PreparedApproval(PreparedApproval&&) noexcept = default;
PreparedApproval& PreparedApproval::operator=(PreparedApproval&&) noexcept = default;
PreparedApproval::~PreparedApproval() = default;
std::optional<std::string> PreparedApproval::File(std::string_view path) const {
  for (const config::ApprovalFileBytes& file : read_.files) {
    if (file.path == path) return file.bytes;
  }
  return std::nullopt;
}

CodeDescription::CodeDescription() = default;
CodeDescription::CodeDescription(const CodeDescription&) = default;
CodeDescription& CodeDescription::operator=(const CodeDescription&) = default;
CodeDescription::~CodeDescription() = default;

CodeTrust::CodeTrust(base::FilePath data_folder, base::FilePath config_folder, scoped_refptr<const os_crypt_async::Encryptor> encryptor)
    : data_folder_(data_folder), config_folder_(std::move(config_folder)), store_(std::move(data_folder), std::move(encryptor)) {
  // Set once for the whole browser, whatever number of windows make one of these on whatever threads: C++ runs the initializer of a local static once, and the others wait.
  static const bool suffix_check_set = (config::SetPublicSuffixCheck(&IsPublicSuffix), true);
  (void)suffix_check_set;
}
CodeTrust::~CodeTrust() = default;

config::QuarantinePut CodeTrust::PutFolder(config::CodeKind kind, const std::string& id, const std::string& source, base::Time now) {
  config::CodeOrigin origin;
  origin.from = config::OriginFrom::kFolder;
  origin.folder = source;
  return PutFetched(kind, id, source, std::move(origin), now);
}

config::QuarantinePut CodeTrust::PutFetched(config::CodeKind kind, const std::string& id, const std::string& source, config::CodeOrigin origin, base::Time now) {
  return Put(kind, id, source, std::move(origin), now, config::QuarantinePutRules());
}

config::QuarantinePut CodeTrust::PutFromSharedFile(config::CodeKind kind, const std::string& id, const std::string& source, const std::string& file_name,
                                                   const std::string& expected_hash, base::Time now) {
  if (!config::IsQuarantineHash(expected_hash)) {
    config::QuarantinePut put;
    put.problems.push_back("It was not said which files these have to be, so nothing was put aside");
    return put;
  }
  config::CodeOrigin origin;
  origin.from = config::OriginFrom::kBundle;
  origin.file = file_name;
  config::QuarantinePutRules rules;
  rules.may_evict = false;
  rules.expected_hash = expected_hash;
  return Put(kind, id, source, std::move(origin), now, rules);
}

config::QuarantinePut CodeTrust::Put(config::CodeKind kind, const std::string& id, const std::string& source, config::CodeOrigin origin, base::Time now,
                                     const config::QuarantinePutRules& rules) {
  const TrustListing approved = store_.List();
  if (!approved.whole) {
    config::QuarantinePut put;
    put.problems.push_back("The approvals could not be read, so nothing was put aside: " + approved.error);
    return put;
  }
  return config::PutFolderInQuarantine(data_folder_.AsUTF8Unsafe(), kind, id, source, origin, Seconds(now), ApprovedKeys(approved), rules);
}

config::WaitingVersions CodeTrust::Waiting() {
  config::WaitingVersions waiting;
  const config::QuarantineListing listing = config::ListQuarantine(data_folder_.AsUTF8Unsafe());
  const TrustListing approved = store_.List();
  waiting.whole = listing.whole && approved.whole;
  if (!listing.whole) {
    waiting.note = "Some of what came from elsewhere could not be looked at.";
  } else if (!approved.whole) {
    waiting.note = "The approvals could not be read, so versions that are approved may be listed too.";
  }
  for (const config::QuarantinedVersion& version : listing.versions) {
    bool is_approved = false;
    for (const auto& [item, record] : approved.records) {
      is_approved = is_approved || (item == version.item && record.hash == version.hash);
    }
    // A record whose files are not in place (the approval was interrupted between the record and the copy) leaves the version waiting: it is not approved until it is there.
    if (is_approved) {
      const std::optional<config::QuarantineKey> parsed = config::ParseQuarantineName(version.item);
      const std::optional<std::string> there = parsed ? config::ConfigItemHash(config_folder_.AsUTF8Unsafe(), parsed->kind, parsed->id) : std::nullopt;
      is_approved = there && *there == version.hash;
    }
    if (!is_approved) waiting.versions.push_back(version);
  }
  std::stable_sort(waiting.versions.begin(), waiting.versions.end(), [](const config::QuarantinedVersion& a, const config::QuarantinedVersion& b) { return a.at > b.at; });
  return waiting;
}

CodeDescription CodeTrust::Describe(config::CodeKind kind, const std::string& id, const std::string& hash) {
  CodeDescription description;
  description.kind = kind;
  description.id = id;
  description.hash = hash;
  const config::QuarantineRead next = config::ReadQuarantined(data_folder_.AsUTF8Unsafe(), kind, id, hash);
  if (!next.ok) {
    description.error = next.absent ? "That version is not waiting any more." : next.error;
    return description;
  }
  const TrustLookup trust = store_.Get(kind, id);
  if (trust.kind == TrustLookup::Kind::kError) {
    description.error = "What was approved before cannot be read: " + trust.error;
    return description;
  }
  // The baseline of a change is the last approval whose files were read back at the destination (the committed record), and only while the files there are still those: an
  // approval that did not go through, or a copy edited by hand since, is no baseline, and the review shows whole files.
  bool has_record = trust.kind == TrustLookup::Kind::kPresent;
  if (has_record) {
    const std::optional<std::string> installed = config::ConfigItemHash(config_folder_.AsUTF8Unsafe(), kind, id);
    has_record = installed && config::IsStillApproved(trust.record, *installed);
  }
  config::QuarantineRead approved_version;
  if (has_record && trust.record.hash != hash) {
    approved_version = config::ReadQuarantined(data_folder_.AsUTF8Unsafe(), kind, id, trust.record.hash);
  }
  config::ApprovalInput input;
  input.next = &next.value.item;
  input.next_files = &next.value.files;
  if (approved_version.ok) {
    input.approved = &approved_version.value.item;
    input.approved_files = &approved_version.value.files;
  }
  input.approved_record = has_record ? &trust.record : nullptr;
  input.origin = &next.value.origin;
  input.name = next.value.name;
  input.in_config_folder_now = ConfigPlace(config_folder_, kind, id) != There::kNothing;
  description.origin = next.value.origin;
  description.view = config::BuildApprovalView(input);
  description.ok = true;
  return description;
}

namespace {

// Settles one record: the new files in place are recorded, otherwise the old copy is as it was. Returns what became of it.
enum class Settled { kCommitted, kRolledBack, kStuck };
Settled Settle(CodeTrustStore& store, const base::FilePath& config_folder, const config::TrustTransaction& transaction, std::string* said) {
  const config::TransactionRecovery recovery = config::RecoverTransaction(config_folder.AsUTF8Unsafe(), transaction);
  const std::string item = config::QuarantineItemName(transaction.kind, transaction.id);
  std::string error;
  switch (recovery.outcome) {
    case config::TransactionRecovery::Outcome::kStuck: {
      std::string paths;
      for (const std::string& path : recovery.paths) paths += (paths.empty() ? "" : ", ") + path;
      *said = "An approval of " + item + " was cut short and could not be settled" + (recovery.said.empty() ? "" : " (" + recovery.said + ")") + "." +
              (paths.empty() ? "" : " A person has to look at: " + paths + ".");
      return Settled::kStuck;
    }
    case config::TransactionRecovery::Outcome::kCommitted:
      // Recorded now: the files are the approved ones, read back from where they are.
      if (!store.Put(transaction.kind, transaction.id, transaction.pending, &error)) {
        *said = "The files of " + item + " are in place, but the approval could not be recorded yet: " + error;
        return Settled::kStuck;
      }
      break;
    case config::TransactionRecovery::Outcome::kRolledBack:
      break;
  }
  if (!store.DeleteTransaction(transaction.kind, transaction.id, &error)) {
    *said = "An approval of " + item + " was settled, but its record could not be taken away: " + error;
    return Settled::kStuck;
  }
  return recovery.outcome == config::TransactionRecovery::Outcome::kCommitted ? Settled::kCommitted : Settled::kRolledBack;
}

}  // namespace

CodeRecovery CodeTrust::RecoverTransactions() {
  CodeRecovery report;
  const TransactionListing listing = store_.ListTransactions();
  report.whole = listing.whole;
  if (!listing.whole) report.problems.push_back("The records of approvals that were under way could not be read: " + listing.error);
  for (const config::TrustTransaction& transaction : listing.transactions) {
    std::string said;
    switch (Settle(store_, config_folder_, transaction, &said)) {
      case Settled::kCommitted: ++report.committed; break;
      case Settled::kRolledBack: ++report.rolled_back; break;
      case Settled::kStuck:
        report.problems.push_back(said);
        if (transaction.kind == config::CodeKind::kMod) report.stuck_mods.push_back(transaction.id);
        break;
    }
  }
  return report;
}

PreparedApproval CodeTrust::Prepare(ApprovalClick click, config::CodeKind kind, const std::string& id, const std::string& hash, const config::CodeOrigin& shown) {
  PreparedApproval prepared;
  prepared.kind_ = kind;
  prepared.id_ = id;
  if (!click.valid()) {
    prepared.error_ = "Only a click of the person approves.";
    return prepared;
  }
  config::QuarantineRead next = config::ReadQuarantined(data_folder_.AsUTF8Unsafe(), kind, id, hash);
  if (!next.ok) {
    prepared.error_ = next.absent ? "That version is not waiting any more." : next.error;
    return prepared;
  }
  if (next.value.origin != shown) {
    prepared.origin_changed_ = true;
    prepared.error_ = "Where this version came from changed after it was shown to you, so it was not approved.";
    return prepared;
  }
  prepared.read_ = std::move(next.value);
  prepared.ok_ = true;
  return prepared;
}

// The record of the approval is written before anything in the config folder changes, the files are published, and the approval is the one on record only after the destination
// was read back. Recovery acts on that record's names and on nothing else.
config::ApprovalOutcome CodeTrust::Finish(PreparedApproval prepared, base::Time now) {
  const config::CodeKind kind = prepared.kind_;
  const std::string id = prepared.id_;
  const bool origin_changed = prepared.origin_changed_;
  config::ApprovalOutcome outcome = Install(std::move(prepared), now);
  outcome.origin_changed = origin_changed;
  // Asked of the store after all of it, however it ended: a record that is still there (or cannot be read) keeps a mod held until a recovery settles it.
  outcome.record_left = !id.empty() && store_.GetTransaction(kind, id).kind != TransactionLookup::Kind::kAbsent;
  return outcome;
}

config::ApprovalOutcome CodeTrust::Install(PreparedApproval prepared, base::Time now) {
  config::ApprovalOutcome outcome;
  if (!prepared.ok_) {
    outcome.error = prepared.error_.empty() ? "Nothing was prepared." : prepared.error_;
    return outcome;
  }
  const config::CodeKind kind = prepared.kind_;
  const std::string id = prepared.id_;
  const config::QuarantinedItem& next = prepared.read_;
  // What an earlier approval of this item left is settled first, from its record.
  const TransactionLookup earlier = store_.GetTransaction(kind, id);
  if (earlier.kind == TransactionLookup::Kind::kError) {
    outcome.error = "The record of an earlier approval cannot be read, so nothing was approved: " + earlier.error;
    return outcome;
  }
  if (earlier.kind == TransactionLookup::Kind::kPresent) {
    std::string said;
    if (Settle(store_, config_folder_, earlier.transaction, &said) == Settled::kStuck) {
      outcome.error = "Nothing was approved. " + said;
      return outcome;
    }
  }
  const TrustLookup before = store_.Get(kind, id);
  if (before.kind == TrustLookup::Kind::kError) {
    outcome.error = "The approvals cannot be read, so nothing was approved: " + before.error;
    return outcome;
  }
  if (!store_.CanSeal()) {
    outcome.error = "The key that seals approvals is not available (the Keychain did not give it), so nothing was approved.";
    return outcome;
  }
  const There old_place = ConfigPlace(config_folder_, kind, id);
  if (old_place == There::kUnknown) {
    outcome.error = "What is in the config folder now could not be looked at, so nothing was approved.";
    return outcome;
  }
  config::TrustTransaction transaction;
  transaction.kind = kind;
  transaction.id = id;
  transaction.new_hash = next.hash;
  transaction.pending.hash = next.hash;
  transaction.pending.origin = next.origin;
  transaction.pending.author = next.origin.from == config::OriginFrom::kSync ? next.origin.device : std::string();
  transaction.pending.n = config::NextApprovalCounter(before.kind == TrustLookup::Kind::kPresent ? &before.record : nullptr, next.origin);
  transaction.pending.approved_at = Seconds(now);
  transaction.had_old = old_place == There::kSomething;
  if (transaction.had_old) transaction.old_hash = config::ConfigItemHash(config_folder_.AsUTF8Unsafe(), kind, id).value_or(std::string());
  const std::string hex = RandomHex();
  transaction.staged = config::StagedName(hex.substr(0, 16));
  transaction.parked = config::ParkedName(hex.substr(16, 16));
  std::string error;
  if (!store_.PutTransaction(transaction, &error)) {
    outcome.error = "The approval could not be written down, so nothing was approved. " + error;
    return outcome;
  }
  // For the history of the config folder (config_history.h), in which the change is then listed as an approval: the files that are about to be there. A mod has no text in it, only a stamp of
  // the folder that is there afterwards.
  const bool is_mod = kind == config::CodeKind::kMod;
  std::vector<std::string> noted;
  if (const std::string destination = config::ConfigDestination(kind, id); !is_mod && !destination.empty()) {
    std::map<std::string, std::string> files;
    for (const config::ApprovalFileBytes& file : next.files) files[config::DestinationIsFolder(kind) ? destination + "/" + file.path : destination] = file.bytes;
    noted = NoteConfigReplace(destination, files, config::HistorySource::kApproval);
  }
  config::InstallPlan plan;
  plan.staged = transaction.staged;
  plan.parked = transaction.parked;
  const config::InstallResult install = config::InstallApprovedItem(config_folder_.AsUTF8Unsafe(), next, plan, [&](const std::string& name) {
    return KeepConfigCopy(config_folder_, name, now).Ok();
  });
  if (install.ok && is_mod) NoteConfigMod(id, config::HistorySource::kApproval);
  if (!install.ok) {
    DropConfigNotes(noted);
    // What the install did is undone by the same rules as after a crash; the record goes when that is done, and stays when it cannot be.
    outcome.error = install.error;
    std::string said;
    if (Settle(store_, config_folder_, transaction, &said) == Settled::kStuck) outcome.error += " " + said;
    return outcome;
  }
  outcome.ok = true;
  outcome.replaced = install.replaced;
  // The destination was read back and holds the hash: this approval is the one on record. If that cannot be written now, the record of the approval stays, and the next
  // listing or approval finishes it (the files are in place and read back).
  if (!store_.Put(kind, id, transaction.pending, &error)) {
    outcome.note = "The files are in place, but the approval could not be recorded yet; it is finished the next time Crescent looks. " + error;
    return outcome;
  }
  if (!store_.DeleteTransaction(kind, id, &error)) outcome.note = "The approval is recorded, but its working record could not be taken away yet.";
  return outcome;
}

config::ApprovalOutcome CodeTrust::Approve(ApprovalClick click, config::CodeKind kind, const std::string& id, const std::string& hash, const config::CodeOrigin& shown, base::Time now) {
  return Finish(Prepare(std::move(click), kind, id, hash, shown), now);
}

CodeTrust::State CodeTrust::StateOf(config::CodeKind kind, const std::string& id) {
  const TrustLookup trust = store_.Get(kind, id);
  if (trust.kind == TrustLookup::Kind::kError) return State::kUnknown;
  if (trust.kind == TrustLookup::Kind::kAbsent) return State::kNotApproved;
  // An approval with nothing at the destination now is no approval of anything there; something that is there and is not the approved files (or is no valid item) is the person's.
  const There there = ConfigPlace(config_folder_, kind, id);
  if (there == There::kUnknown) return State::kUnknown;
  if (there == There::kNothing) return State::kNotApproved;
  const std::optional<std::string> now = config::ConfigItemHash(config_folder_.AsUTF8Unsafe(), kind, id);
  return now && config::IsStillApproved(trust.record, *now) ? State::kApproved : State::kLocal;
}

}  // namespace crescent
