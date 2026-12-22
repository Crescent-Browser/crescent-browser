// Copyright 2026 Crescent Authors. MIT License.
// Following a library that another computer moved (hosted_follow.h). The account's library is on a Personal Hub or on Crescent Cloud, one computer moves it (hosted_move.h), and
// every other Mac of the account goes on where it is now by itself, with its Profile links, its local data and every change it has not sent. The core proves the move and makes
// the change in one transaction (DesktopReplica::FollowHosting). Here is everything the browser decides around it: when to look and when to wait, when this Mac must not follow, the
// order of the steps, what is written beside the replica and how that is put right after a stop, and what the person is told. No Chromium types, so that hosted_follow_smoke
// checks all of it against a host that stops after any step.
//
// WHAT IS WRITTEN, in this order. The replica is the truth; everything else is put right from it.
//   1. The note (the account's slot, Local State): "this pairing may be changing kind", with the account's id of the pairing as a Personal Hub's. Kept before the core is asked.
//   2. The core's own transaction in replica.sqlite: the new place. (FollowHosting; all of it or none.)
//   3. The `account` file beside replica.sqlite: the id the folder is opened under.
//   4. The slot: that id, and that the pairing has joined.
//   5. The Profile's choice of Crescent Cloud: let go when the new place is a computer.
//   6. The session's saved id of a Personal Hub: let go (the next lookup writes it again).
//   7. The note is removed, once 3 to 6 are on disk.
// A stop before 1 changed nothing. A stop anywhere after 1 leaves the note, and the next start opens the replica as each kind in turn (Flow::Repair): the one that opens is where
// the library is for this Mac, and 3 to 7 are written again from that. Each is safe to repeat. While the note is there the pairing is opened by nothing else.
#ifndef CRESCENT_HOSTED_FOLLOW_POLICY_H_
#define CRESCENT_HOSTED_FOLLOW_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/computer_word.h"

namespace crescent::hosted_follow {

// ---- Why to look ----
enum class Reason {
  kNone,
  kMoved,      // the place said, under the key this Mac pinned, that it gave the library up (HUB_MOVED), or Crescent Cloud that it has none (NOT_FOUND, VAULT_RETIRED)
  kPlacement,  // the account names another place than the pairing's
  kSilence,    // no answer, or one nobody signed: at most a reason to ask, after a wait
  kAsked,      // the person's Try Again, a network change, waking up: whatever is waiting runs now
};
// What the code of a failed pull or push says. `hosted`: the pairing is with Crescent Cloud. Every other refusal is about this computer or the moment, not about where the library is.
inline Reason ReasonOfError(std::string_view error, bool hosted) {
  if (error == "HUB_MOVED") return Reason::kMoved;
  if (hosted && (error == "NOT_FOUND" || error == "VAULT_RETIRED")) return Reason::kMoved;
  if (error == "UNAVAILABLE") return Reason::kSilence;
  return Reason::kNone;
}

// ---- May this Mac follow ----
enum class Kept { kNothing, kSettled, kUnderWay };  // what is kept of this Mac's own move to or from Crescent Cloud (settled: over, its card not dismissed yet)
struct Facts {
  bool account = false;    // one account is signed in here, and the pairing is its own
  bool joined = false;     // the pairing holds the library
  bool removed = false;    // this Mac was removed from the library: the path for that says so
  bool hosts_hub = false;  // this Mac is the account's Hub
  bool hub_move = false;   // anything is kept of a move of the Hub between two computers
  Kept hosted_move = Kept::kNothing;
  bool leaving = false;    // signing out, forgetting a pairing, quitting
};
enum class May { kYes, kLeaving, kNoAccount, kRemoved, kHub, kOwnMove, kNotJoined, kClearOldMove };
inline May MayFollow(const Facts& f) {
  if (f.leaving) return May::kLeaving;
  if (!f.account) return May::kNoAccount;
  if (f.removed) return May::kRemoved;
  if (f.hosts_hub) return May::kHub;
  if (f.hub_move || f.hosted_move == Kept::kUnderWay) return May::kOwnMove;  // that move decides what this computer is (hosted_move.h, hub_move.h)
  if (!f.joined) return May::kNotJoined;
  if (f.hosted_move == Kept::kSettled) return May::kClearOldMove;  // nothing is followed while anything of a move is kept: a card nobody dismissed makes way first
  return May::kYes;
}
// An account's answer that would call this Mac's pairing stale when the library only moved: a pairing with Crescent Cloud, and the account has a computer for a Hub now. Nothing is
// forgotten, claimed, sold or paired while that is so.
inline bool KeepsPairing(bool hosted_slot, std::string_view role, std::string_view hosting) { return hosted_slot && role != "none" && hosting == "personal"; }

// While the note is there the pairing is opened by the look alone, which takes the note away first: what is saved beside the replica may still name the old kind. One that is open
// already as asked stays as it is.
inline bool MayOpen(std::string_view note, bool open_as_asked) { return note.empty() || open_as_asked; }

// ---- When ----
inline constexpr int64_t kFirstRetryMs = 60 * 1000;
inline constexpr int64_t kLongestRetryMs = 30 * 60 * 1000;
// About a minute, doubling to half an hour, by how many looks ended without the Mac at the new place.
inline int64_t BackoffMs(int failures) {
  if (failures <= 0) return 0;
  int64_t wait = kFirstRetryMs;
  for (int i = 1; i < failures && wait < kLongestRetryMs; ++i) wait *= 2;
  return std::min(wait, kLongestRetryMs);
}
struct Timing {
  int failures = 0;
  int64_t not_before_ms = 0;
};
// How long from now to look for this reason; nullopt for not at all.
inline std::optional<int64_t> RunIn(Reason reason, const Timing& timing, int64_t now_ms) {
  if (reason == Reason::kNone) return std::nullopt;
  if (reason == Reason::kAsked) return 0;
  const int64_t due = std::max<int64_t>(0, timing.not_before_ms - now_ms);
  if (reason == Reason::kSilence && timing.failures == 0) return kFirstRetryMs;  // a place that is quiet for a moment is not asked about at once
  return due;
}

// How one look ended.
enum class End {
  kFollowed,  // this Mac is at the place the library is at now
  kNotMoved,  // there is nothing to follow
  kWaiting,   // a computer has the library and cannot be reached
  kLater,     // something did not answer or could not be kept
  kRemoved,   // this Mac was removed from the library
  kNothing,   // not this feature's to do
};
inline Timing After(End end, Timing timing, int64_t now_ms) {
  if (end == End::kFollowed || end == End::kRemoved) return Timing();
  ++timing.failures;
  timing.not_before_ms = now_ms + BackoffMs(timing.failures);
  return timing;
}
// These look again by themselves; the others wait for the next reason.
inline bool LooksAgain(End end) { return end == End::kWaiting || end == End::kLater; }
// Whether the person is told that the library cannot be reached. A look that could not finish says nothing new, so what is shown does not flicker while it is tried again.
inline bool Waiting(bool before, End end) { return end == End::kWaiting || (end == End::kLater && before); }

// ---- What the core answered ----
// The receipts are followed with the chain this Mac knows first; only when that is too short to check them is the chain asked of the place the library is at now.
inline bool NeedsChain(std::string_view error) { return error == "BAD_MEMBERSHIP" || error == "BAD_HOSTING_TRANSFER"; }
struct Step {  // one answer of FollowHosting
  bool ok = false;
  bool moved = false;
  bool to_cloud = false;
  std::string error;
};
template <typename Membership>
struct ChainAnswer {  // one answer of ChainAt
  bool ok = false;
  Membership membership{};
  std::string error;
};
// `follow(membership)` is FollowHosting, `chain()` is ChainAt at the new place, `known` the empty chain that stands for this Mac's own.
template <typename Membership, typename Follow, typename Chain>
Step FollowWithChain(const Membership& known, Follow follow, Chain chain) {
  const Step first = follow(known);
  if (first.ok || !NeedsChain(first.error)) return first;
  const ChainAnswer<Membership> longer = chain();
  if (!longer.ok) return Step{.error = longer.error};
  return follow(longer.membership);
}
enum class Followed { kMoved, kNotMoved, kNoAddress, kRemoved, kFailed };
inline Followed FollowedOf(const Step& step) {
  if (step.ok) return step.moved ? Followed::kMoved : Followed::kNotMoved;
  if (step.error == "NO_PRIVATE_ROUTE") return Followed::kNoAddress;
  if (step.error == "DEVICE_REVOKED") return Followed::kRemoved;  // the core says this only for a removal it has checked and kept
  return Followed::kFailed;
}

// ---- Where the computer is ----
struct Address {
  std::string host;
  int port = 0;
  friend bool operator==(const Address& a, const Address& b) { return a.host == b.host && a.port == b.port; }
};
inline constexpr size_t kAddressLimit = 8;
// What was found on this network now first, then what the computer itself says through the account (its pairing code), then a VPN address the person set. Each once.
inline std::vector<Address> Addresses(const std::vector<Address>& nearby, const std::vector<Address>& linked, const std::vector<Address>& vpn) {
  std::vector<Address> all;
  for (const auto* list : {&nearby, &linked, &vpn}) {
    for (const Address& one : *list) {
      if (all.size() < kAddressLimit && !one.host.empty() && one.port > 0 && one.port <= 65535 && std::find(all.begin(), all.end(), one) == all.end()) all.push_back(one);
    }
  }
  return all;
}

// ---- The look itself ----
struct AccountRow {  // the account service's lookup
  int status = 0;
  std::string role;          // none | host | client
  std::string hosting;       // cloud | personal
  std::string relationship;  // the account's id of the pairing with its Hub: the same over a move
};
struct Pairing {
  bool hosted = false;       // it is with Crescent Cloud
  std::string relationship;  // the id it is saved under
};
enum class Receipts { kHave, kNone, kLater };
struct Read {  // the open pairing, and the receipts' last word about who has the library
  bool ok = false;
  bool removed = false;
  std::string new_key;   // the key the computer there must have
  std::string computer;  // what that computer calls itself; "" when this Mac has never heard
};
struct Answer {
  Followed followed = Followed::kFailed;
  bool to_cloud = false;
};

// What the browser does for a look (hosted_follow.cc). Every callback is called at most once; a host that is stopping calls none. Every write is safe to repeat.
class Host {
 public:
  virtual ~Host() = default;
  virtual Facts CurrentFacts() = 0;
  virtual Pairing CurrentPairing() = 0;
  virtual std::string HostedRelationship() = 0;  // the id a pairing with Crescent Cloud is saved under
  virtual void ClearOldMove() = 0;
  // Asking.
  virtual void Lookup(std::function<void(AccountRow)> done) = 0;
  virtual void FetchReceipts(std::function<void(Receipts)> done) = 0;  // every page, with this account's session; the host keeps them
  virtual void ReadPairing(std::function<void(Read)> done) = 0;
  virtual void FindAddresses(std::function<void(std::vector<Address>)> done) = 0;
  virtual void Probe(const Address& address, const std::string& key, std::function<void(bool)> done) = 0;  // what answers there says it has that key
  virtual void Follow(const std::optional<Address>& address, std::function<void(Answer)> done) = 0;          // FollowWithChain on the open pairing
  // Writing (the numbers are those above).
  virtual void WriteNote(const std::string& personal, std::function<void(bool)> done) = 0;                    // 1; on disk when it answers
  virtual void WriteMarker(const std::string& relationship, std::function<void(bool)> done) = 0;              // 3
  virtual void WriteSlot(const std::string& relationship) = 0;                                                // 4
  virtual void ForgetCloudChoice() = 0;                                                                       // 5
  virtual void ForgetSessionRelationship() = 0;                                                               // 6
  virtual void Flush(std::function<void(bool)> done) = 0;                                                     // 4 to 6 are on disk
  virtual void ClearNote() = 0;                                                                               // 7
  // The pairing.
  virtual void ClosePairing() = 0;
  virtual void OpensAs(bool hosted, std::function<void(bool)> done) = 0;  // the replica, closed here, opens as this kind
  virtual void OpenPairing(bool hosted, const std::string& relationship) = 0;  // nothing changes when it is open so already
};

// One look, one at a time. The owner keeps it with a shared_ptr and drops it to cancel: nothing that answers later does anything.
class Flow : public std::enable_shared_from_this<Flow> {
 public:
  using Done = std::function<void(End, const std::string& computer)>;
  static std::shared_ptr<Flow> Create(Host* host, Done done) { return std::shared_ptr<Flow>(new Flow(*host, std::move(done))); }
  ~Flow();

  // Is the library somewhere else, and if it is, go there.
  void Follow() {
    const May may = MayFollow(host_.get().CurrentFacts());
    if (may == May::kClearOldMove) {
      host_.get().ClearOldMove();
      return Finish(End::kLater);
    }
    if (may != May::kYes) return Finish(may == May::kRemoved ? End::kRemoved : End::kNothing);
    host_.get().Lookup(Then<AccountRow>([](Flow& flow, AccountRow row) { flow.OnLookup(std::move(row)); }));
  }

  // At a start that finds the note (`personal` is what it holds): the records beside the replica are put right from the replica.
  void Repair(const std::string& personal) {
    if (!host_.get().CurrentFacts().account || host_.get().CurrentFacts().leaving) return Finish(End::kNothing);
    personal_ = personal;
    host_.get().ClosePairing();
    TryKind(host_.get().CurrentPairing().hosted, /*first=*/true);
  }

 private:
  Flow(Host& host, Done done);

  // A callback that does nothing once this look is dropped.
  template <typename T>
  std::function<void(T)> Then(void (*next)(Flow&, T)) {
    return [weak = weak_from_this(), next](T value) {
      if (auto flow = weak.lock()) next(*flow, std::move(value));
    };
  }
  // The end is told once, and last: the owner may drop this look in it.
  void Finish(End end) {
    if (!done_) return;
    auto self = shared_from_this();
    Done done = std::move(done_);
    done_ = nullptr;
    done(end, computer_);
  }

  void OnLookup(AccountRow row) {
    if (row.status != 200) return Finish(End::kLater);
    if (row.role == "none") return Finish(End::kNothing);  // the account has no library's place at all: the setup's own rules
    if (row.relationship.empty() || (row.hosting != "cloud" && row.hosting != "personal")) return Finish(End::kLater);
    const Pairing pairing = host_.get().CurrentPairing();
    // A pairing with a Hub under another id is a Hub the account no longer has, not a move: the setup's own rules.
    if (!pairing.hosted && pairing.relationship != row.relationship) return Finish(End::kNothing);
    personal_ = row.relationship;
    to_cloud_ = row.hosting == "cloud";
    // The look reads and changes the open pairing. After moves made while this Mac was off nothing else opens it: the account's answer no longer fits it.
    host_.get().OpenPairing(pairing.hosted, pairing.relationship);
    host_.get().FetchReceipts(Then<Receipts>([](Flow& flow, Receipts receipts) {
      if (receipts == Receipts::kNone) return flow.Finish(End::kNotMoved);
      if (receipts != Receipts::kHave) return flow.Finish(End::kLater);
      flow.host_.get().ReadPairing(flow.Then<Read>([](Flow& f, Read read) { f.OnRead(std::move(read)); }));
    }));
  }

  void OnRead(Read read) {
    if (!read.ok) return Finish(End::kLater);
    if (read.removed) return Finish(End::kRemoved);
    computer_ = read.computer;
    key_ = read.new_key;
    if (to_cloud_) return Ask(std::nullopt);  // the service has one address
    host_.get().FindAddresses(Then<std::vector<Address>>([](Flow& flow, std::vector<Address> found) {
      flow.addresses_ = std::move(found);
      flow.Probe(0);
    }));
  }

  void Probe(size_t at) {
    if (at >= addresses_.size()) return Ask(std::nullopt);  // the core says whether these receipts lead to a computer at all
    tried_ = at;
    host_.get().Probe(addresses_[at], key_, Then<bool>([](Flow& flow, bool there) {
      if (there) return flow.Ask(flow.addresses_[flow.tried_]);
      flow.Probe(flow.tried_ + 1);
    }));
  }

  // Everything that was asked for took time: whether this Mac may still follow is asked again before the note, and the note is on disk before the core is asked.
  void Ask(std::optional<Address> address) {
    if (MayFollow(host_.get().CurrentFacts()) != May::kYes) return Finish(End::kNothing);
    address_ = std::move(address);
    host_.get().WriteNote(personal_, Then<bool>([](Flow& flow, bool kept) {
      if (!kept) return flow.Finish(End::kLater);
      if (MayFollow(flow.host_.get().CurrentFacts()) != May::kYes) {
        flow.host_.get().ClearNote();
        return flow.Finish(End::kNothing);
      }
      flow.host_.get().Follow(flow.address_, flow.Then<Answer>([](Flow& f, Answer answer) { f.OnAnswer(answer); }));
    }));
  }

  void OnAnswer(Answer answer) {
    if (answer.followed == Followed::kMoved) {
      host_.get().ClosePairing();  // that replica object is finished
      return Settle(answer.to_cloud);
    }
    host_.get().ClearNote();  // the core changed nothing about where the library is
    switch (answer.followed) {
      case Followed::kNotMoved: return Finish(End::kNotMoved);
      case Followed::kNoAddress: return Finish(End::kWaiting);
      case Followed::kRemoved: {
        // The removal is kept in the replica: opened again, it shows as removed, and the path for that takes over.
        const Pairing pairing = host_.get().CurrentPairing();
        host_.get().ClosePairing();
        host_.get().OpenPairing(pairing.hosted, pairing.relationship);
        return Finish(End::kRemoved);
      }
      default: return Finish(End::kLater);
    }
  }

  void TryKind(bool hosted, bool first) {
    hosted_ = hosted;
    first_ = first;
    host_.get().OpensAs(hosted, Then<bool>([](Flow& flow, bool opened) {
      if (opened) return flow.Settle(flow.hosted_);
      if (flow.first_) return flow.TryKind(!flow.hosted_, false);
      flow.Finish(End::kLater);  // neither opens (a store that cannot be read now): the note stays and nothing else opens the pairing
    }));
  }

  void Settle(bool hosted) {
    hosted_ = hosted;
    relationship_ = hosted ? host_.get().HostedRelationship() : personal_;
    host_.get().WriteMarker(relationship_, Then<bool>([](Flow& flow, bool written) {
      if (!written) return flow.Finish(End::kLater);
      flow.host_.get().WriteSlot(flow.relationship_);
      if (!flow.hosted_) flow.host_.get().ForgetCloudChoice();
      flow.host_.get().ForgetSessionRelationship();
      flow.host_.get().Flush(flow.Then<bool>([](Flow& f, bool kept) {
        if (!kept) return f.Finish(End::kLater);
        f.host_.get().ClearNote();
        f.host_.get().OpenPairing(f.hosted_, f.relationship_);
        f.Finish(End::kFollowed);
      }));
    }));
  }

  // (Not a pointer: Chromium asks a member pointer to be its raw_ptr, and this header uses none of Chromium. The host owns its look.)
  std::reference_wrapper<Host> host_;
  Done done_;
  std::string personal_, relationship_, key_, computer_;
  bool to_cloud_ = false, hosted_ = false, first_ = false;
  std::vector<Address> addresses_;
  std::optional<Address> address_;
  size_t tried_ = 0;
};

inline Flow::Flow(Host& host, Done done) : host_(host), done_(std::move(done)) {}
inline Flow::~Flow() = default;

// ---- What the person reads ----
// Normally nothing: the Mac follows and syncs on. Only while a computer has the library and cannot be reached.
inline constexpr std::string_view kTryAgainText = "Try Again";
inline constexpr size_t kComputerNameLimit = 64;
// A computer's own name, fit to stand in a sentence: no control characters, one line, not endless. "" when there is none to show.
inline std::string ComputerName(std::string_view name) {
  std::string clean;
  for (char c : name) {
    const auto byte = static_cast<unsigned char>(c);
    clean.push_back(byte < 0x20 || byte == 0x7f ? ' ' : c);
  }
  while (!clean.empty() && clean.back() == ' ') clean.pop_back();
  while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
  if (clean.size() > kComputerNameLimit) {
    size_t size = kComputerNameLimit;
    while (size > 0 && (static_cast<unsigned char>(clean[size]) & 0xc0) == 0x80) --size;  // never half a character
    clean.resize(size);
  }
  return clean;
}
inline std::string WaitingText(std::string_view computer) {
  const std::string name = ComputerName(computer);
  return "Your library moved to " + (name.empty() ? std::string("another of your computers") : name) +
         ", which this " CRESCENT_COMPUTER " can’t reach yet. Changes made here are kept and sent once it can.";
}
// The library is elsewhere and this Mac cannot go after it by itself now (a move of its own, a pairing that never finished, another library).
inline constexpr std::string_view kMovedText = "Your library moved. This " CRESCENT_COMPUTER " keeps its changes here and catches up once it can.";

}  // namespace crescent::hosted_follow

#endif  // CRESCENT_HOSTED_FOLLOW_POLICY_H_
