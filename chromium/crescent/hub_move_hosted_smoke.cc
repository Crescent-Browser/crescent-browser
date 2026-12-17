// Copyright 2026 Crescent Authors. MIT License.
// The handover between two computers and a vault that has been on Crescent Cloud (hub_move_policy.h), pure, over every combination of what a computer can know: such a vault is never
// handed over directly; the Hub being left is let go locally only when no offer can have been sent; a computer that may have sent an accept keeps what it staged until the account
// service has decided; and a Hub folder that holds only the traces of a hosted move does not stop a new Hub. Also run with no Chromium build by tools/check-policy-smokes.sh.
#include <stdio.h>

#include <set>
#include <string>
#include <vector>

#include "crescent/hub_move_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) { ++g_failures; fprintf(stderr, "FAIL %s\n", what.c_str()); }
}

// BEGIN hub-move-hosted-smoke
namespace hm = crescent::hub_move;

void CloudFrozenHub() {
  for (int bits = 0; bits < 64; ++bits) {
    hm::FrozenFacts f;
    f.store_answered = bits & 1;
    f.offer_may_have_been_sent = bits & 2;
    f.own_record = bits & 4;
    f.hosted_history = bits & 8;
    f.hosted_move = bits & 16;
    f.waited_too_long = bits & 32;
    const hm::FrozenAction action = hm::NextFrozen(f);
    const std::string what = std::string(f.store_answered ? "answered" : "silent") + (f.offer_may_have_been_sent ? " maysent" : "") + (f.own_record ? " own" : "") + (f.hosted_history ? " history" : "") +
                             (f.hosted_move ? " cloudmove" : "") + (f.waited_too_long ? " late" : "");
    if (!f.store_answered) Check(action == hm::FrozenAction::kWait, "a store that did not answer lets nothing go: " + what);
    if (action == hm::FrozenAction::kUnfreeze) Check(f.store_answered && !f.offer_may_have_been_sent, "the Hub is let go locally only when no offer can have been sent: " + what);
    if (action == hm::FrozenAction::kOffer) Check(!f.hosted_history && !f.hosted_move && !f.waited_too_long, "nothing is offered for a vault that has been on Crescent Cloud, during a move there, or too late: " + what);
    if (action == hm::FrozenAction::kOffer && f.offer_may_have_been_sent) Check(f.own_record, "a record another run signed is not offered again: " + what);
    if (f.store_answered && f.offer_may_have_been_sent && (f.hosted_history || f.waited_too_long || !f.own_record)) Check(action == hm::FrozenAction::kCancel, "only the account service ends it: " + what);
    if (f.store_answered && !f.offer_may_have_been_sent && f.hosted_history) Check(action == hm::FrozenAction::kUnfreeze, "a hosted vault with nothing signed: the Hub is let go: " + what);
    if (f.store_answered && !f.hosted_history && !f.hosted_move && !f.waited_too_long && !f.offer_may_have_been_sent) Check(action == hm::FrozenAction::kOffer, "an ordinary frozen Hub goes on: " + what);
  }
}

void CloudOfferAnswers() {
  Check(hm::AdoptedSeq("prepared", false) == 0 && hm::AdoptedSeq("frozen", false) == 0, "no record signed: no offer was sent");
  Check(hm::AdoptedSeq("frozen", true) == -1, "a frozen Hub with a signed record may have offered");
  Check(hm::AdoptedSeq("offered", true) == -1 && hm::AdoptedSeq("offered", false) == -1 && hm::AdoptedSeq("moved", true) == -1, "an offered or moved one did");
  for (int status : {400, 401, 403, 404, 429}) Check(hm::OfferRefused(status), "a definite refusal: " + std::to_string(status));
  for (int status : {0, 200, 408, 409, 500, 502, 503}) Check(!hm::OfferRefused(status), "no decision: " + std::to_string(status));

  hm::FromFacts from;
  from.state = hm::FromState::kFrozen;
  Check(hm::NextFrom(from, false) == hm::FromAction::kUnfreeze, "frozen, no number, nothing signed");
  from.record_cached = true;
  Check(hm::NextFrom(from, false) == hm::FromAction::kCancel, "a signed record counts as an offer whatever the number says");
}

void CloudAccepting() {
  hm::ToState state{};
  Check(hm::ParseToState("accepting", &state) && state == hm::ToState::kAccepting && hm::ToName(hm::ToState::kAccepting) == "accepting", "`accepting` is kept across a restart");
  Check(!hm::MayCancel(hm::ToState::kAccepting), "no Cancel once an accept may have been sent");
  for (int bits = 0; bits < 64; ++bits) {
    hm::ToFacts f;
    f.state = hm::ToState::kAccepting;
    f.account.answered = bits & 1;
    f.account.host = bits & 2;
    f.account.client = bits & 4;
    f.account.pending_mine = bits & 8;
    f.staged_complete = bits & 16;
    f.a_offered = bits & 32;
    if (f.account.host && f.account.client) continue;
    if (!f.account.answered && (f.account.host || f.account.client || f.account.pending_mine)) continue;
    const hm::ToAction action = hm::NextTo(f);
    const std::string what = std::string(f.account.answered ? "answered" : "silent") + (f.account.host ? " host" : "") + (f.account.client ? " client" : "") + (f.account.pending_mine ? " mine" : "");
    Check(action != hm::ToAction::kAbandon && action != hm::ToAction::kRestartStaging, "what was staged is never made again or dropped on a guess: " + what);
    if (!f.account.answered) Check(action == hm::ToAction::kWait, "the account is asked first: " + what);
    if (f.account.host) Check(action == hm::ToAction::kSwap, "committed: the swap: " + what);
    if (f.account.client && f.account.pending_mine) Check(action == hm::ToAction::kAcceptAgain, "still offered: the same accept again: " + what);
    if (f.account.client && !f.account.pending_mine) Check(action == hm::ToAction::kResumeSync, "cancelled: given up: " + what);
  }
}

void CloudHistory() {
  Check(!hm::StoreForbidsHandover(false, "v1", "v1"), "a store with no hosted history forbids nothing");
  Check(hm::StoreForbidsHandover(true, "v1", "v1"), "the vault's own history does");
  Check(!hm::StoreForbidsHandover(true, "v2", "v1"), "another vault's does not");
  Check(hm::StoreForbidsHandover(true, "", "v1") && hm::StoreForbidsHandover(true, "v1", ""), "a history whose vault cannot be told apart does");
  for (hm::ToState s : {hm::ToState::kPreparing, hm::ToState::kCopying, hm::ToState::kWaiting, hm::ToState::kStaging, hm::ToState::kStaged, hm::ToState::kAccepting, hm::ToState::kAccepted,
                        hm::ToState::kSwapped, hm::ToState::kAbandoned}) {
    const bool sent = s == hm::ToState::kAccepting || s == hm::ToState::kAccepted || s == hm::ToState::kSwapped;
    Check(hm::AbandonsForHistory(s, true) == !sent, "B gives up for hosted history until an accept may have left: " + std::string(hm::ToName(s)));
    Check(!hm::AbandonsForHistory(s, false), "and not without it: " + std::string(hm::ToName(s)));
  }
}

void CloudFounding() {
  for (int bits = 0; bits < 16; ++bits) {
    const bool vault = bits & 1, hosting = bits & 2, history = bits & 4, device_rows = bits & 8;
    Check(hm::SetAsideBeforeFounding(vault, hosting, history, device_rows) == (!vault && !device_rows && (hosting || history)),
          "only a Hub folder with a hosted move's traces and no vault is set aside: " + std::to_string(bits));
  }
  const std::string aside = hm::SetAsideHubFolder("20260101-000000");
  Check(aside.rfind(hm::RetiredHubFolder(""), 0) != 0, "it is not counted among the Hubs this computer had: its vault cannot be named");
}
// What is staged for a new Hub leaves out the linked folders that are no Profile any more.
void CloudGoneFolders() {
  const std::vector<std::string> linked = {"Default", "Profile 1", "Profile 2", ""};
  std::set<std::string> asked;
  const std::set<std::string> gone = hm::GoneFolders(linked, [&asked](const std::string& folder) {
    asked.insert(folder);
    return folder == "Profile 1" || folder.empty();
  });
  Check(gone == std::set<std::string>{"Profile 1"}, "a Profile deleted here and still linked is one of the gone ones, and no other");
  Check(asked == std::set<std::string>{"Default", "Profile 1", "Profile 2"}, "every linked folder is asked about");
  Check(hm::GoneFolders({}, [](const std::string&) { return true; }).empty(), "no links, nothing gone");
}
// END hub-move-hosted-smoke

}  // namespace

int main() {
  CloudFrozenHub();
  CloudOfferAnswers();
  CloudAccepting();
  CloudHistory();
  CloudFounding();
  CloudGoneFolders();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
