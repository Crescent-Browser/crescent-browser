// Copyright 2026 Crescent Authors. MIT License.
// The rules of following a library another computer moved (hosted_follow_policy.h), against a browser that can stop before and after every write. The block between the markers
// also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "crescent/hosted_follow_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN hosted-follow-smoke
using crescent::hosted_follow::AccountRow;
using crescent::hosted_follow::Address;
using crescent::hosted_follow::Answer;
using crescent::hosted_follow::End;
using crescent::hosted_follow::Facts;
using crescent::hosted_follow::Followed;
using crescent::hosted_follow::Flow;
using crescent::hosted_follow::Kept;
using crescent::hosted_follow::May;
using crescent::hosted_follow::Pairing;
using crescent::hosted_follow::Read;
using crescent::hosted_follow::Reason;
using crescent::hosted_follow::Receipts;
using crescent::hosted_follow::Step;
using crescent::hosted_follow::Timing;
namespace hf = crescent::hosted_follow;

const char* const kUuid = "0f4b8f8e-6f1e-4c59-9a57-6d1a2a0c5b11";
const char* const kHostedId = "7a1c2f3d-9b0e-4d21-8c43-1f2e3d4c5b6a";

// A Mac: what is on its disk, what the replica says, and what the account and the two places answer. `writes` counts every change that outlives the browser; the browser stops at
// write number `stop_at`, before it lands or right after.
struct Mac {
  // The replica: where it points, and the changes not sent yet (nothing here may ever lose one).
  bool replica_hosted = false;
  std::string replica_key = "old";
  int unsent = 3;
  // Beside it.
  std::string marker = kUuid, slot = kUuid, note;
  bool joined = true;
  bool cloud_choice = false;
  std::string session = kUuid;
  // The world.
  bool library_hosted = true;   // where the account's library is now
  std::string library_key = "cloud";
  bool moved_ever = true;
  AccountRow row{.status = 200, .role = "client", .hosting = "cloud", .relationship = kUuid};
  Receipts receipts = Receipts::kHave;
  bool removed = false, chain_refused = false;
  bool read_fails = false, read_removed = false;                          // the open pairing cannot be read; it already shows this Mac removed
  bool note_fails = false, marker_fails = false, flush_fails = false;    // a record that cannot be kept
  int searches = 0, asked_core = 0;
  std::string computer = "Mac mini";
  std::vector<Address> addresses;
  Address good{"192.168.1.20", 59730};
  Facts facts{.account = true, .joined = true};
  // The browser.
  bool open = true, open_hosted = false;
  int writes = 0, stop_at = -1;
  bool stop_after = false, dead = false;
  std::vector<std::string> log;
};

class FakeHost : public hf::Host {
 public:
  explicit FakeHost(Mac* mac) : mac_(*mac) {}
  Mac& m() const { return mac_.get(); }  // (not a reference member: Chromium asks that to be its raw_ref, and this file uses none of Chromium)
  std::reference_wrapper<Mac> mac_;
  std::vector<std::function<void()>> queue;

  void Pump() {
    while (!queue.empty() && !m().dead) AnswerOne();
    queue.clear();
  }
  void AnswerOne() {  // the oldest thing asked for is answered
    const auto next = queue.front();
    queue.erase(queue.begin());
    next();
  }
  template <typename T>
  void Later(std::function<void(T)> done, T value) {
    queue.push_back([done, value] { done(value); });
  }
  // One change that outlives the browser.
  void Write(const std::string& what, const std::function<void()>& change) {
    if (m().dead) return;
    const bool here = ++m().writes == m().stop_at;
    if (here && !m().stop_after) {
      m().dead = true;
      return;
    }
    m().log.push_back(what);
    change();
    if (here) m().dead = true;
  }

  Facts CurrentFacts() override { return m().facts; }
  Pairing CurrentPairing() override { return {.hosted = m().slot == kHostedId, .relationship = m().slot}; }
  std::string HostedRelationship() override { return kHostedId; }
  void ClearOldMove() override { Write("clear old move", [&] { m().facts.hosted_move = Kept::kNothing; }); }
  void Lookup(std::function<void(AccountRow)> done) override { Later(done, m().row); }
  void FetchReceipts(std::function<void(Receipts)> done) override { Later(done, m().receipts); }
  void ReadPairing(std::function<void(Read)> done) override {
    Check(m().open, "the pairing is read while it is open");
    Later(done, Read{.ok = !m().read_fails, .removed = m().read_removed, .new_key = m().library_key, .computer = m().computer});
  }
  void FindAddresses(std::function<void(std::vector<Address>)> done) override {
    ++m().searches;
    Later(done, m().addresses);
  }
  void Probe(const Address& address, const std::string& key, std::function<void(bool)> done) override {
    Later(done, address == m().good && key == m().library_key);
  }
  // The core: all of its transaction or none of it, only with a note on disk, only on the open pairing.
  void Follow(const std::optional<Address>& address, std::function<void(Answer)> done) override {
    Check(!m().note.empty(), "the note is on disk before the core is asked");
    Check(m().open, "the core is asked on the open pairing");
    ++m().asked_core;
    Answer answer{.followed = Followed::kFailed};
    if (m().removed) {
      answer.followed = Followed::kRemoved;
    } else if (!m().moved_ever || (m().library_key == m().replica_key && m().library_hosted == m().replica_hosted)) {
      answer.followed = Followed::kNotMoved;
    } else if (m().chain_refused) {
      answer.followed = Followed::kFailed;
    } else if (!m().library_hosted && !address) {
      answer.followed = Followed::kNoAddress;
    } else {
      Write("core", [&] {
        m().replica_hosted = m().library_hosted;
        m().replica_key = m().library_key;
      });
      answer = {.followed = Followed::kMoved, .to_cloud = m().library_hosted};
    }
    if (!m().dead) Later(done, answer);
  }
  void WriteNote(const std::string& personal, std::function<void(bool)> done) override {
    if (m().note_fails) return Later(done, false);
    Write("note", [&] { m().note = personal; });
    if (!m().dead) Later(done, true);
  }
  void WriteMarker(const std::string& relationship, std::function<void(bool)> done) override {
    Check(!m().open, "the pairing is closed before its folder is renamed");
    if (m().marker_fails) return Later(done, false);
    Write("marker", [&] { m().marker = relationship; });
    if (!m().dead) Later(done, true);
  }
  void WriteSlot(const std::string& relationship) override {
    Write("slot", [&] { m().slot = relationship; m().joined = true; });
  }
  void ForgetCloudChoice() override { Write("choice", [&] { m().cloud_choice = false; }); }
  void ForgetSessionRelationship() override { Write("session", [&] { m().session.clear(); }); }
  void Flush(std::function<void(bool)> done) override { Later(done, !m().flush_fails); }
  void ClearNote() override { Write("clear note", [&] { m().note.clear(); }); }
  void ClosePairing() override { m().open = false; }
  void OpensAs(bool hosted, std::function<void(bool)> done) override {
    Check(!m().open, "a trial open is made with nothing else open");
    Later(done, hosted == m().replica_hosted);
  }
  void OpenPairing(bool hosted, const std::string& relationship) override {
    if (m().dead) return;
    Check(hf::MayOpen(m().note, m().open), "nothing is opened while the note is there");
    Check(hosted == m().replica_hosted && relationship == m().marker && relationship == m().slot, "the pairing opens as what the replica is, under the id the folder has");
    m().open = true;
    m().open_hosted = hosted;
  }
};

struct Result {
  std::optional<End> end;
  std::string computer;
};
Result Look(Mac& mac) {
  FakeHost host(&mac);
  Result result;
  auto done = [&](End end, const std::string& computer) {
    Check(!result.end.has_value(), "one end a look");
    result = {end, computer};
  };
  auto flow = Flow::Create(&host, done);
  flow->Follow();
  host.Pump();
  return result;
}
// The next start: a note is looked at before anything opens the pairing.
Result Start(Mac& mac) {
  mac.dead = false;
  mac.stop_at = -1;
  mac.open = false;
  FakeHost host(&mac);
  Result result;
  if (mac.note.empty()) {
    mac.open = true;
    mac.open_hosted = mac.replica_hosted;
    return result;
  }
  auto flow = Flow::Create(&host, [&](End end, const std::string&) { result.end = end; });
  flow->Repair(mac.note);
  host.Pump();
  return result;
}

// A Mac paired with a Personal Hub whose library went to Crescent Cloud.
Mac ToCloud() { return Mac(); }
// A Mac on Crescent Cloud whose library went home to another computer.
Mac ToComputer() {
  Mac m;
  m.replica_hosted = true;
  m.replica_key = "cloud";
  m.marker = m.slot = kHostedId;
  m.cloud_choice = true;
  m.session.clear();
  m.library_hosted = false;
  m.library_key = "new hub";
  m.row.hosting = "personal";
  m.addresses = {{"192.168.1.9", 59730}, {"192.168.1.20", 59730}};
  m.open_hosted = true;
  return m;
}
// Every record says what the replica says, the note is gone, and nothing unsent was lost.
void CheckSettled(const Mac& m, const std::string& what) {
  const std::string id = m.replica_hosted ? kHostedId : kUuid;
  Check(m.marker == id, what + ": the folder's id");
  Check(m.slot == id && m.joined, what + ": the saved pairing, still joined");
  Check(m.note.empty(), what + ": the note is gone");
  Check(m.replica_hosted || !m.cloud_choice, what + ": no choice of Crescent Cloud is left for a computer's pairing");
  Check(!m.replica_hosted || m.session.empty() || m.session != kUuid, what + ": no saved id of a Personal Hub for a Cloud pairing");
  Check(m.open && m.open_hosted == m.replica_hosted, what + ": open, as what it is");
  Check(m.unsent == 3, what + ": nothing unsent was lost");
}

void FollowReasons() {
  Check(hf::ReasonOfError("HUB_MOVED", false) == Reason::kMoved && hf::ReasonOfError("HUB_MOVED", true) == Reason::kMoved, "a signed handover is a reason to look");
  Check(hf::ReasonOfError("NOT_FOUND", true) == Reason::kMoved && hf::ReasonOfError("VAULT_RETIRED", true) == Reason::kMoved, "Crescent Cloud has it no longer");
  Check(hf::ReasonOfError("NOT_FOUND", false) == Reason::kNone && hf::ReasonOfError("VAULT_RETIRED", false) == Reason::kNone, "a Personal Hub's NOT_FOUND is about something else");
  Check(hf::ReasonOfError("UNAVAILABLE", false) == Reason::kSilence && hf::ReasonOfError("UNAVAILABLE", true) == Reason::kSilence, "no answer is only a reason to ask");
  for (const char* code : {"", "DEVICE_REVOKED", "ENTITLEMENT_INACTIVE", "MOVE_IN_PROGRESS", "UNAUTHORIZED", "STORE_UNAVAILABLE", "NOT_READY"})
    Check(hf::ReasonOfError(code, false) == Reason::kNone && hf::ReasonOfError(code, true) == Reason::kNone, std::string("not about where the library is: ") + code);
}

void FollowMay() {
  Facts yes{.account = true, .joined = true};
  Check(hf::MayFollow(yes) == May::kYes, "a joined Mac of the account follows");
  auto with = [&](auto change) {
    Facts f = yes;
    change(f);
    return hf::MayFollow(f);
  };
  Check(with([](Facts& f) { f.account = false; }) == May::kNoAccount, "only with the pairing's own account");
  Check(with([](Facts& f) { f.joined = false; }) == May::kNotJoined, "a pairing that never held the library has nothing to follow with");
  Check(with([](Facts& f) { f.removed = true; }) == May::kRemoved, "a removed Mac is removed");
  Check(with([](Facts& f) { f.hosts_hub = true; }) == May::kHub, "the Hub is not a follower");
  Check(with([](Facts& f) { f.hub_move = true; }) == May::kOwnMove, "a move of the Hub between computers is kept");
  Check(with([](Facts& f) { f.hosted_move = Kept::kUnderWay; }) == May::kOwnMove, "a move of this Mac's own is under way");
  Check(with([](Facts& f) { f.hosted_move = Kept::kSettled; }) == May::kClearOldMove, "a move that is over makes way before anything is followed");
  Check(with([](Facts& f) { f.leaving = true; }) == May::kLeaving, "nothing while signing out or quitting");
  Check(with([](Facts& f) { f.joined = false; f.hosted_move = Kept::kSettled; }) == May::kNotJoined, "nothing is cleared for a Mac that would not follow");

  Check(hf::KeepsPairing(true, "client", "personal") && hf::KeepsPairing(true, "host", "personal"), "a Cloud pairing whose library went home is not stale");
  Check(!hf::KeepsPairing(true, "none", "personal") && !hf::KeepsPairing(true, "client", "cloud") && !hf::KeepsPairing(false, "client", "personal"), "every other pairing is judged as before");
  Check(hf::MayOpen("", false) && hf::MayOpen("", true) && hf::MayOpen(kUuid, true), "no note, or open already");
  Check(!hf::MayOpen(kUuid, false), "a note keeps a closed pairing closed to everything but its look");
}

void FollowTiming() {
  const int64_t minute = 60 * 1000;
  int failures = 0;
  for (const int64_t wait : {0, 1, 2, 4, 8, 16, 30, 30, 30}) {
    Check(hf::BackoffMs(failures) == wait * minute, "about a minute doubling to half an hour, after " + std::to_string(failures));
    ++failures;
  }
  Check(hf::BackoffMs(1000) == 30 * minute, "never past half an hour");
  Timing fresh;
  Check(hf::RunIn(Reason::kMoved, fresh, 5) == std::optional<int64_t>(0) && hf::RunIn(Reason::kPlacement, fresh, 5) == std::optional<int64_t>(0), "a proof or another place looks at once");
  Check(hf::RunIn(Reason::kSilence, fresh, 5) == std::optional<int64_t>(minute), "a quiet place waits first");
  Check(!hf::RunIn(Reason::kNone, fresh, 5).has_value(), "no reason, no look");
  Timing failed = hf::After(End::kLater, fresh, 1000);
  Check(failed.failures == 1 && failed.not_before_ms == 1000 + minute, "a look that failed waits a minute");
  failed = hf::After(End::kWaiting, failed, 2000);
  Check(failed.failures == 2 && failed.not_before_ms == 2000 + 2 * minute, "and then two");
  Check(hf::RunIn(Reason::kMoved, failed, 2000 + minute) == std::optional<int64_t>(minute), "the same proof again waits its turn");
  Check(hf::RunIn(Reason::kSilence, failed, 2000 + 3 * minute) == std::optional<int64_t>(0), "and runs when it is due");
  Check(hf::RunIn(Reason::kAsked, failed, 2000) == std::optional<int64_t>(0), "Try Again, a network change and waking run at once");
  Check(hf::After(End::kFollowed, failed, 3000).failures == 0 && hf::After(End::kRemoved, failed, 3000).failures == 0, "over: counted from nothing again");
  Check(hf::After(End::kNotMoved, fresh, 0).not_before_ms == minute, "a place that has not moved is not asked again at once");
  Check(hf::LooksAgain(End::kWaiting) && hf::LooksAgain(End::kLater), "these look again by themselves");
  for (End end : {End::kFollowed, End::kNotMoved, End::kRemoved, End::kNothing}) Check(!hf::LooksAgain(end), "the others wait for a reason");
  Check(hf::Waiting(false, End::kWaiting) && hf::Waiting(true, End::kLater) && !hf::Waiting(false, End::kLater), "said once it is known, and kept while it is tried");
  for (End end : {End::kFollowed, End::kNotMoved, End::kRemoved, End::kNothing}) Check(!hf::Waiting(true, end), "and taken back once it is not so");
}

void FollowChain() {
  Check(hf::NeedsChain("BAD_MEMBERSHIP") && hf::NeedsChain("BAD_HOSTING_TRANSFER"), "too short a chain");
  Check(!hf::NeedsChain("NO_PRIVATE_ROUTE") && !hf::NeedsChain("DEVICE_REVOKED") && !hf::NeedsChain("NOT_READY") && !hf::NeedsChain(""), "nothing else");
  int follows = 0, chains = 0;
  auto run = [&](Step first, bool chain_ok, const std::string& chain_error) {
    follows = chains = 0;
    return hf::FollowWithChain(
        std::string("known"),
        [&](const std::string& membership) {
          ++follows;
          if (membership == "known") return first;
          Check(membership == "longer", "followed again with what the new place gave");
          return Step{.ok = true, .moved = true, .to_cloud = true};
        },
        [&] {
          ++chains;
          Check(follows == 1, "this Mac's own chain first");
          return hf::ChainAnswer<std::string>{.ok = chain_ok, .membership = "longer", .error = chain_error};
        });
  };
  Check(run({.ok = true, .moved = true}, true, "").ok && follows == 1 && chains == 0, "its own chain was enough");
  Check(run({.error = "NO_PRIVATE_ROUTE"}, true, "").error == "NO_PRIVATE_ROUTE" && chains == 0, "no address: no chain is asked for");
  Check(run({.error = "BAD_HOSTING_TRANSFER"}, true, "").moved && chains == 1 && follows == 2, "too short: asked, and followed again");
  Check(run({.error = "BAD_MEMBERSHIP"}, false, "UNAVAILABLE").error == "UNAVAILABLE" && follows == 1, "a chain that could not be had is the answer");
  Check(hf::FollowedOf({.ok = true, .moved = true}) == Followed::kMoved && hf::FollowedOf({.ok = true}) == Followed::kNotMoved, "moved or not");
  Check(hf::FollowedOf({.error = "NO_PRIVATE_ROUTE"}) == Followed::kNoAddress && hf::FollowedOf({.error = "DEVICE_REVOKED"}) == Followed::kRemoved, "no address; removed");
  Check(hf::FollowedOf({.error = "BAD_HOSTING_TRANSFER"}) == Followed::kFailed && hf::FollowedOf({.error = "UNAVAILABLE"}) == Followed::kFailed, "anything else failed");

  const std::vector<Address> found = hf::Addresses({{"10.0.0.2", 1}, {"10.0.0.3", 2}}, {{"10.0.0.3", 2}, {"10.0.0.4", 3}, {"", 4}, {"10.0.0.9", 0}, {"10.0.0.9", 70000}}, {{"100.64.0.1", 5}});
  Check(found == std::vector<Address>{{"10.0.0.2", 1}, {"10.0.0.3", 2}, {"10.0.0.4", 3}, {"100.64.0.1", 5}}, "nearby, then the computer's own list, then the VPN, each once");
  std::vector<Address> many;
  for (int i = 1; i <= 20; ++i) many.push_back({"10.0.1." + std::to_string(i), 9});
  Check(hf::Addresses(many, {}, {}).size() == hf::kAddressLimit, "never more than a few are tried");
}

void FollowToCloud() {
  Mac m = ToCloud();
  Check(Look(m).end == End::kFollowed, "it follows to Crescent Cloud");
  CheckSettled(m, "to Cloud");
  Check(m.searches == 0, "Crescent Cloud has one address: none is looked for");
  Check(m.log == std::vector<std::string>{"note", "core", "marker", "slot", "session", "clear note"}, "the writes, in order");
}

void FollowToComputer() {
  // Moves made while this Mac was off: nothing in this run has opened the pairing, and the look opens it.
  Mac off = ToComputer();
  off.open = false;
  Check(Look(off).end == End::kFollowed, "from a pairing nothing had opened");
  CheckSettled(off, "nothing had opened it");

  Mac m = ToComputer();
  const Result result = Look(m);
  Check(result.end == End::kFollowed, "it follows to the other computer");
  CheckSettled(m, "to a computer");
  Check(m.log == std::vector<std::string>{"note", "core", "marker", "slot", "choice", "session", "clear note"}, "the writes, in order");

  // From one computer to another (there and back through Crescent Cloud while this Mac was off): the records stay, the pairing is opened anew.
  Mac n = ToComputer();
  n.replica_hosted = false;
  n.marker = n.slot = kUuid;
  n.cloud_choice = false;
  Check(Look(n).end == End::kFollowed, "from computer to computer");
  CheckSettled(n, "computer to computer");

  // No address answers: nothing is written, and the person is told which computer.
  Mac lost = ToComputer();
  lost.addresses = {{"192.168.1.9", 59730}};
  const Result waiting = Look(lost);
  Check(waiting.end == End::kWaiting && waiting.computer == "Mac mini", "the computer is named");
  Check(lost.replica_hosted && lost.marker == kHostedId && lost.slot == kHostedId && lost.note.empty() && lost.unsent == 3 && lost.open, "and nothing changed");
  lost.addresses.push_back(lost.good);
  Check(Look(lost).end == End::kFollowed, "found later");
  CheckSettled(lost, "found later");
}

void FollowNothingToDo() {
  auto quiet = [](Mac m, End end, const std::string& what) {
    const Result result = Look(m);
    Check(result.end == end, what);
    Check(m.writes == 0 || m.note.empty(), what + ": no note is left");
    Check(m.replica_key == "old" && m.marker == kUuid && m.slot == kUuid && m.open && m.unsent == 3, what + ": nothing changed");
  };
  Mac m = ToCloud();
  m.receipts = Receipts::kNone;
  quiet(m, End::kNotMoved, "the library never moved");
  m = ToCloud();
  m.receipts = Receipts::kLater;
  quiet(m, End::kLater, "the receipts could not be had");
  m = ToCloud();
  m.row.status = 0;
  quiet(m, End::kLater, "the account did not answer");
  m = ToCloud();
  m.row.role = "none";
  quiet(m, End::kNothing, "an account with no Hub at all");
  m = ToCloud();
  m.row.relationship = "3d9a1c52-1111-4222-8333-944455556666";
  quiet(m, End::kNothing, "another Hub than this pairing's is no move");
  m = ToCloud();
  m.row.hosting.clear();
  quiet(m, End::kLater, "an answer that names no place");
  m = ToCloud();
  m.read_fails = true;
  quiet(m, End::kLater, "the open pairing could not be read");
  m = ToCloud();
  m.moved_ever = false;
  quiet(m, End::kNotMoved, "the core finds the library where this Mac looks");
  m = ToCloud();
  m.chain_refused = true;
  quiet(m, End::kLater, "the new place's chain could not be had");
  for (auto change : std::vector<std::function<void(Facts&)>>{[](Facts& f) { f.account = false; }, [](Facts& f) { f.hosts_hub = true; }, [](Facts& f) { f.hub_move = true; },
                                                              [](Facts& f) { f.hosted_move = Kept::kUnderWay; }, [](Facts& f) { f.joined = false; }, [](Facts& f) { f.leaving = true; }}) {
    Mac no = ToCloud();
    change(no.facts);
    quiet(no, End::kNothing, "a Mac that must not follow");
    Check(no.writes == 0, "and nothing at all is written");
  }
  // A card of a move that is over is cleared before anything is followed.
  Mac card = ToCloud();
  card.facts.hosted_move = Kept::kSettled;
  Check(Look(card).end == End::kLater && card.log == std::vector<std::string>{"clear old move"} && card.replica_key == "old", "cleared first");
  Check(Look(card).end == End::kFollowed, "followed next");
  CheckSettled(card, "after the card");
}

void FollowRemoved() {
  Mac m = ToCloud();
  m.removed = true;
  Check(Look(m).end == End::kRemoved, "a removed Mac comes out as removed");
  Check(m.replica_key == "old" && m.marker == kUuid && m.slot == kUuid && m.note.empty() && m.open && m.unsent == 3, "not as followed");
  Mac known = ToCloud();
  known.facts.removed = true;
  Check(Look(known).end == End::kRemoved && known.writes == 0, "one already known to be removed is left to that path");
  Mac shown = ToCloud();
  shown.read_removed = true;  // the pull before this look has found out
  Check(Look(shown).end == End::kRemoved && shown.writes == 0 && shown.asked_core == 0, "the pairing shows the removal: no further step");
}

void FollowCancelled() {
  // Signing out, another account and quitting drop the look: whatever answers afterwards does nothing.
  for (int after = 0; after < 8; ++after) {
    Mac m = ToComputer();
    FakeHost host(&m);
    bool ended = false;
    auto flow = Flow::Create(&host, [&](End, const std::string&) { ended = true; });
    flow->Follow();
    for (int i = 0; i < after && !host.queue.empty(); ++i) host.AnswerOne();
    if (ended) break;
    const int writes = m.writes;
    flow.reset();
    host.Pump();
    Check(m.writes == writes && !ended, "nothing after the look is dropped, at answer " + std::to_string(after));
    Start(m);
    const bool left_to_do = m.replica_hosted;  // the core had not moved it yet
    const Result next = Look(m);
    Check(next.end == (left_to_do ? End::kFollowed : End::kNotMoved), "and the next one finishes it");
    CheckSettled(m, "after being dropped at answer " + std::to_string(after));
  }
  // What this Mac is may change while something is asked: it is looked at again before the note and before the core.
  Mac m = ToCloud();
  FakeHost host(&m);
  std::optional<End> end;
  auto flow = Flow::Create(&host, [&](End e, const std::string&) { end = e; });
  flow->Follow();
  m.facts.hosted_move = Kept::kUnderWay;  // a move of this Mac's own begins while the account is asked
  host.Pump();
  Check(end == End::kNothing && m.writes == 0 && m.replica_key == "old", "it does not follow");

  Mac late = ToCloud();
  FakeHost later(&late);
  std::optional<End> late_end;
  auto second = Flow::Create(&later, [&](End e, const std::string&) { late_end = e; });
  second->Follow();
  while (late.note.empty() && !later.queue.empty()) later.AnswerOne();
  late.facts.hosted_move = Kept::kUnderWay;  // or while the note is written
  later.Pump();
  Check(late_end == End::kNothing && late.asked_core == 0 && late.note.empty() && late.replica_key == "old", "the note is taken back and the core is not asked");

  // A look dropped between the note and the core leaves the pairing open: the repair in the same run closes it before it tries anything.
  Mac held = ToCloud();
  held.note = kUuid;
  FakeHost same_run(&held);
  auto repair = Flow::Create(&same_run, [](End, const std::string&) {});
  repair->Repair(held.note);
  same_run.Pump();
  Check(held.open && !held.open_hosted && held.note.empty() && held.replica_key == "old", "put right as what it still is");
}

// A record that cannot be kept ends the look there; nothing that depends on it is done.
void FollowUnkept() {
  Mac m = ToCloud();
  m.note_fails = true;
  Check(Look(m).end == End::kLater && m.asked_core == 0 && m.writes == 0, "no note, no step of the core");
  m.note_fails = false;
  Check(Look(m).end == End::kFollowed, "kept the next time");
  CheckSettled(m, "after a note that could not be written");

  for (const bool marker : {true, false}) {
    Mac n = ToCloud();
    (marker ? n.marker_fails : n.flush_fails) = true;
    const std::string what = marker ? "the folder's id could not be written" : "the records are not known to be on disk";
    Check(Look(n).end == End::kLater, what + ": not over");
    Check(n.note == kUuid && !n.open, what + ": the note stays and nothing opens the pairing");
    (marker ? n.marker_fails : n.flush_fails) = false;
    Start(n);
    CheckSettled(n, what + ", at the next start");
  }
}

// The browser stops before and after every write of a follow, and again during the repair: the next start puts everything right from the replica.
void FollowStops() {
  int stops = 0;
  for (const bool to_cloud : {true, false}) {
    Mac whole = to_cloud ? ToCloud() : ToComputer();
    Look(whole);
    for (int at = 1; at <= whole.writes; ++at) {
      for (const bool after : {false, true}) {
        ++stops;
        Mac m = to_cloud ? ToCloud() : ToComputer();
        m.stop_at = at;
        m.stop_after = after;
        Look(m);
        const std::string what = std::string(to_cloud ? "to Cloud" : "to a computer") + ", stopped " + (after ? "after " : "before ") + whole.log[at - 1];
        Check(m.dead, what + ": stopped");
        Check(m.unsent == 3, what + ": nothing lost");
        // A stop during the repair too, at each of its writes.
        Mac again = m;
        Start(again);
        for (int second = 1; second <= again.writes - m.writes; ++second) {
          Mac twice = m;
          twice.dead = false;
          twice.open = false;
          twice.stop_at = m.writes + second;
          twice.stop_after = after;
          FakeHost host(&twice);
          auto flow = Flow::Create(&host, [](End, const std::string&) {});
          flow->Repair(twice.note);
          host.Pump();
          Start(twice);
          if (twice.replica_hosted == twice.library_hosted && twice.replica_key == twice.library_key) CheckSettled(twice, what + ", and again during the repair");
        }
        Start(m);
        if (!(m.replica_hosted == m.library_hosted && m.replica_key == m.library_key)) {
          // The core had not been asked, or had not committed: everything is as before, and the next look does it.
          Check(m.note.empty() && m.slot == m.marker && m.slot == (m.replica_hosted ? kHostedId : kUuid), what + ": as before");
          Check(Look(m).end == End::kFollowed, what + ": followed at the next look");
        }
        CheckSettled(m, what);
      }
    }
  }
  Check(stops == 26, "every write of both directions, before and after: " + std::to_string(stops));

  // A store that opens as neither kind just now: the note stays, and nothing is opened.
  Mac m = ToCloud();
  m.note = kUuid;
  m.open = false;
  class Unreadable : public FakeHost {
   public:
    using FakeHost::FakeHost;
    void OpensAs(bool, std::function<void(bool)> done) override { Later(done, false); }
  } host(&m);
  std::optional<End> end;
  auto flow = Flow::Create(&host, [&](End e, const std::string&) { end = e; });
  flow->Repair(m.note);
  host.Pump();
  Check(end == End::kLater && m.note == kUuid && !m.open && m.writes == 0, "kept for later");
  // And a repair is made only for the account the note's pairing belongs to.
  Mac other = ToCloud();
  other.note = kUuid;
  other.facts.account = false;
  Start(other);
  Check(other.writes == 0 && other.note == kUuid, "another account's pairing is not touched");
  Mac leaving = ToCloud();
  leaving.note = kUuid;
  leaving.facts.leaving = true;
  Start(leaving);
  Check(leaving.writes == 0 && leaving.note == kUuid, "nothing is put right while signing out or quitting");
}

void FollowWords() {
  Check(hf::WaitingText("Mac mini") == "Your library moved to Mac mini, which this " CRESCENT_COMPUTER " can’t reach yet. Changes made here are kept and sent once it can.", "named");
  Check(hf::WaitingText("") == "Your library moved to another of your computers, which this " CRESCENT_COMPUTER " can’t reach yet. Changes made here are kept and sent once it can.", "not named");
  Check(hf::kTryAgainText == "Try Again", "the button");
  Check(hf::ComputerName("  Study\nMac\t ") == "Study Mac" && hf::ComputerName(" \n ") == "", "one line");
  const std::string lengthy(63, 'a');
  Check(hf::ComputerName(lengthy + "é and more") == lengthy, "bounded, never half a character");
#if defined(_WIN32)
  Check(hf::WaitingText("Mac mini").find("which this PC can\u2019t reach yet") != std::string::npos && std::string(hf::kMovedText) == "Your library moved. This PC keeps its changes here and catches up once it can.", "Windows: this PC");
#else
  Check(std::string(hf::kMovedText) == "Your library moved. This Mac keeps its changes here and catches up once it can.", "this Mac");
#endif
  for (const std::string& text : {hf::WaitingText(""), hf::WaitingText("Mac mini"), std::string(hf::kMovedText), std::string(hf::kTryAgainText)}) {
    for (const char* word : {"vault", "replica", "relationship", "e2e", "Hub key", "receipt", "buy", "subscri", "price", "$"})
      Check(text.find(word) == std::string::npos, "no " + std::string(word) + " in: " + text);
  }
}
// END hosted-follow-smoke
}  // namespace

int main() {
  FollowReasons();
  FollowMay();
  FollowTiming();
  FollowChain();
  FollowToCloud();
  FollowToComputer();
  FollowNothingToDo();
  FollowRemoved();
  FollowCancelled();
  FollowStops();
  FollowUnkept();
  FollowWords();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
