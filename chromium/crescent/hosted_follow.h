// Copyright 2026 Crescent Authors. MIT License.
// This Mac goes after its library when another computer moved it, to Crescent Cloud or home to a Personal Hub. The rules, the order of the steps and the words are
// hosted_follow_policy.h's; here is the browser behind them: when a look starts, what it asks and writes, and what Settings and the sidebar are told. UI thread only; the disk and the
// network are on the replica's own sequence and on workers.
#ifndef CRESCENT_HOSTED_FOLLOW_H_
#define CRESCENT_HOSTED_FOLLOW_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/timer/timer.h"
#include "crescent/hosted_follow_core.h"
#include "crescent/hosted_follow_policy.h"
#include "crescent/hub_rediscovery_policy.h"
#include "crescent/sync_bonjour.h"

class Profile;

namespace crescent {

struct OwnNetwork;
namespace cloud {
class CloudAccount;
}

class HostedFollow : public hosted_follow::Host {
 public:
  static HostedFollow* Get();

  // Nothing, unless a computer has the library and cannot be reached (hosted_follow_policy.h: WaitingText).
  struct View {
    bool waiting = false;
    std::string computer;  // what it calls itself; "" when not known
  };
  const View& view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

  // A reason to look for the pairing of `account` (the open pairing's when empty). Cheap, and safe to call often.
  void Look(hosted_follow::Reason reason, const std::string& account = std::string());
  // What MacSync's last pull said.
  void PullDone(bool reached, const std::string& error);
  // The person pressed Try Again or Sync Now, the network changed or the Mac woke: whatever is waiting runs now.
  void Asked();
  // True while this account's pairing is to be kept and gone after, not released: its setup found the library somewhere else.
  bool Takes(const std::string& account);
  // True when the account's slot holds the note of a look that stopped in the middle. The records beside the replica are put right first; nothing else opens the pairing until then.
  bool Repair(const std::string& account);
  // The account signed out: its look is dropped.
  void Forget(const std::string& account);

 private:
  friend class base::NoDestructor<HostedFollow>;

  HostedFollow();
  ~HostedFollow() override;

  // hosted_follow::Host
  hosted_follow::Facts CurrentFacts() override;
  hosted_follow::Pairing CurrentPairing() override;
  std::string HostedRelationship() override;
  void ClearOldMove() override;
  void Lookup(std::function<void(hosted_follow::AccountRow)> done) override;
  void FetchReceipts(std::function<void(hosted_follow::Receipts)> done) override;
  void ReadPairing(std::function<void(hosted_follow::Read)> done) override;
  void FindAddresses(std::function<void(std::vector<hosted_follow::Address>)> done) override;
  void Probe(const hosted_follow::Address& address, const std::string& key, std::function<void(bool)> done) override;
  void Follow(const std::optional<hosted_follow::Address>& address, std::function<void(hosted_follow::Answer)> done) override;
  void WriteNote(const std::string& personal, std::function<void(bool)> done) override;
  void WriteMarker(const std::string& relationship, std::function<void(bool)> done) override;
  void WriteSlot(const std::string& relationship) override;
  void ForgetCloudChoice() override;
  void ForgetSessionRelationship() override;
  void Flush(std::function<void(bool)> done) override;
  void ClearNote() override;
  void ClosePairing() override;
  void OpensAs(bool hosted, std::function<void(bool)> done) override;
  void OpenPairing(bool hosted, const std::string& relationship) override;

  void Start();
  void OnEnd(hosted_follow::End end, const std::string& computer);
  void Drop();
  void Changed(bool waiting, const std::string& computer);
  hosted_follow::Facts FactsOf(const std::string& account) const;
  // The signed-in account of this id and a Profile it is signed in from; null when there is none.
  cloud::CloudAccount* Acting(const std::string& account, Profile** profile = nullptr) const;
  std::vector<cloud::CloudAccount*> SignedInTo(const std::string& account) const;  // all of them
  // The answer of an earlier look (dropped since) is not taken.
  bool Current(uint64_t run) const { return run == run_ && !!flow_; }
  void NextReceipts(uint64_t run, std::function<void(hosted_follow::Receipts)> done);
  // Looking for the computer: Bonjour, then the pairing code it makes for the account (the link relay), then the VPN address this Mac verified.
  void OnOwnNetwork(uint64_t run, std::function<void(std::vector<hosted_follow::Address>)> done, OwnNetwork own);
  void AskForCode(uint64_t run, std::function<void(std::vector<hosted_follow::Address>)> done);
  void PollCode(uint64_t run, std::string id, int left, std::function<void(std::vector<hosted_follow::Address>)> done);
  void Found(std::function<void(std::vector<hosted_follow::Address>)> done);

  View view_;
  base::RepeatingClosureList observers_;
  std::string account_;  // whose pairing the look is about
  std::shared_ptr<hosted_follow::Flow> flow_;
  uint64_t run_ = 0;
  std::shared_ptr<std::atomic<bool>> cancelled_;  // the look's: set when it is dropped and when the browser quits
  hosted_follow::Timing timing_;
  hosted_follow::Reason pending_ = hosted_follow::Reason::kNone;  // why the next look is due
  hosted_follow::Reason reason_ = hosted_follow::Reason::kNone;   // why the one under way was started
  bool asked_again_ = false;
  bool nothing_placed_ = false;  // the last look for another placement (Takes) found no move to follow
  base::OneShotTimer timer_;

  // What the look under way has learned.
  std::map<int64_t, follow_core::Page> pages_;  // the receipts' pages, by `after`
  follow_core::Receipts receipts_;
  bool to_cloud_ = false;
  follow_core::Pairing pairing_;
  std::vector<hosted_follow::Address> nearby_, linked_;
  std::unique_ptr<SyncBonjourBrowser> browser_;
  base::OneShotTimer code_timer_;
  base::CallbackListSubscription on_terminating_;
  base::WeakPtrFactory<HostedFollow> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_HOSTED_FOLLOW_H_
