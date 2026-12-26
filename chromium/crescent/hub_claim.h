// Copyright 2026 Crescent Authors. MIT License.
// Giving the Hub on this computer to an account: the order of the steps (cloud_account.cc: GiveHubHere runs it with the browser's hands) and what the Hub may do meanwhile
// (phone_sync.cc). Header only, so that a smoke runs the same order and can stop it after any step.
#ifndef CRESCENT_HUB_CLAIM_H_
#define CRESCENT_HUB_CLAIM_H_

#include <cstdint>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "crescent/synced_accounts.h"

namespace crescent::hub_claim {

// Which Hub service something was read or collected from, and whether the Hub rests while it is looked into. Nothing is sent to a Hub that rests, nobody is enrolled by it from
// here, and what was collected before the rest is not sent after it either: it was collected for a Hub that had not been judged, and the look could not see it.
class Gate {
 public:
  // A Hub service was made: what was read or collected for the one before is dropped.
  void Renew() { ++generation_; }
  void Rest() {
    ++rests_;
    ++generation_;
  }
  void Wake() {
    if (rests_ > 0) --rests_;
  }
  bool resting() const { return rests_ > 0; }
  uint64_t generation() const { return generation_; }
  bool MaySend(uint64_t collected) const { return !resting() && collected == generation_; }

 private:
  uint64_t generation_ = 0;
  int rests_ = 0;
};

// What becomes of the record an apply round planned, once the wait for the Profiles' files is over (phone_sync.cc: ApplyRound). It was made from one vault's record: it goes
// into that vault and no other, and not into one that was looked into meanwhile. A record that is dropped costs nothing: the next round plans the same and finds it made.
enum class Record { kWrite, kNotOnDisk, kOtherHub };
inline Record JudgeRecordWrite(const Gate& gate, uint64_t read_from, bool on_disk) {
  if (!gate.MaySend(read_from)) return Record::kOtherHub;
  return on_disk ? Record::kWrite : Record::kNotOnDisk;
}

// The browser's hands (or a smoke's).
struct Steps {
  // The Hub rests until what is returned is let go.
  base::OnceCallback<base::ScopedClosureRunner()> rest;
  // What the Hub holds, looked at on the Hub's own sequence: behind every write already queued there.
  base::OnceCallback<void(base::OnceCallback<void(mac_sync::HubClaim)>)> judge;
  // The account that asked is still the one signed in.
  base::RepeatingCallback<bool()> wanted;
  // Moves the vault aside, whole. False: it is where it was.
  base::OnceCallback<void(const mac_sync::HubClaim&, base::OnceCallback<void(bool)>)> retire;
  // It was moved: what only it had synced is written down.
  base::OnceCallback<void(const mac_sync::HubClaim&)> retired;
  // This computer's Hub is the account's.
  base::OnceClosure assign;
};

enum class End {
  kGiven,     // the Hub here is the account's (the vault that was judged, or an empty one to come)
  kNotMoved,  // it had to be set aside and could not be: nothing was given to anyone
  kChanged,   // the account is no longer the one signed in: nothing was given to anyone
};
using Done = base::OnceCallback<void(End, mac_sync::HubClaim)>;

namespace internal {

inline void Assign(base::ScopedClosureRunner rest, Steps steps, Done done, mac_sync::HubClaim claim) {
  if (!steps.wanted.Run()) {
    rest.RunAndReset();
    std::move(done).Run(End::kChanged, std::move(claim));
    return;
  }
  std::move(steps.assign).Run();
  rest.RunAndReset();  // (only now: a Hub that wakes has its owner)
  std::move(done).Run(End::kGiven, std::move(claim));
}

inline void Retired(base::ScopedClosureRunner rest, Steps steps, Done done, mac_sync::HubClaim claim, bool moved) {
  if (!moved) {
    rest.RunAndReset();
    std::move(done).Run(End::kNotMoved, std::move(claim));
    return;
  }
  std::move(steps.retired).Run(claim);  // (a fact whoever is signed in by now)
  Assign(std::move(rest), std::move(steps), std::move(done), std::move(claim));
}

inline void Judged(base::ScopedClosureRunner rest, Steps steps, Done done, mac_sync::HubClaim claim) {
  if (!claim.set_aside || !steps.wanted.Run()) {
    Assign(std::move(rest), std::move(steps), std::move(done), std::move(claim));
    return;
  }
  auto retire = std::move(steps.retire);
  const mac_sync::HubClaim judged = claim;
  std::move(retire).Run(judged, base::BindOnce(&Retired, std::move(rest), std::move(steps), std::move(done), std::move(claim)));
}

}  // namespace internal

// The Hub rests, is judged behind what was queued for it, is set aside when it must be, and is given to the account; then it wakes. It wakes on every other way out too, also when
// a step's answer is dropped and never comes (the rest goes with the callback that held it).
inline void Give(Steps steps, Done done) {
  base::ScopedClosureRunner rest = std::move(steps.rest).Run();
  auto judge = std::move(steps.judge);
  std::move(judge).Run(base::BindOnce(&internal::Judged, std::move(rest), std::move(steps), std::move(done)));
}

}  // namespace crescent::hub_claim

#endif  // CRESCENT_HUB_CLAIM_H_
