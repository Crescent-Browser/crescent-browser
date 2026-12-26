// Copyright 2026 Crescent Authors. MIT License.
// The words and buttons of the move of the whole library to Crescent Cloud and back (hosted_move_text.h): every state, direction and problem has its own sentence, and a
// button is there only when its call is accepted. The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <string>
#include <vector>

#include "crescent/hosted_move_text.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN hosted-move-text-smoke
namespace mt = crescent::hosted_move;

std::vector<std::string> States() {
  return {"starting", "preparing", "copying", "kit", "switching", "checking", "finishing", "cancelling", "done", "cancelled", "failed"};
}
std::vector<std::string> Directions() {
  return {"upload", "home", ""};
}
// Every code of the driver (hosting_move.h).
std::vector<std::string> Problems() {
  return {"", "offline", "unconfirmed", "disk", "planEnded", "deviceLimit", "storageFull", "account", "realm", "updateRequired", "store", "files",
                                            "membership", "otherMove", "notMember", "notFounder", "notTarget", "unavailable", "refused", "timedOut", "pinMismatch", "conflict",
                                            "replica", "removing"};
}

std::string Lower(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}
// Words a person is not told, and a straight apostrophe where the screens use a curly one.
void Plain(std::string_view text, const std::string& where) {
  const std::string lower = Lower(std::string(text));
  for (const char* word : {"vault", "replica", "hosted", "booking", "price", "buy ", "subscribe", "upgrade", "$", "'"}) {
    Check(lower.find(word) == std::string::npos, where + ": says " + word + " in: " + std::string(text));
  }
}
bool Has(const std::vector<mt::Button>& buttons, mt::Button button) { return std::find(buttons.begin(), buttons.end(), button) != buttons.end(); }

void TextEveryCard() {
  const std::string unknown_waiting = mt::WaitingText([] { mt::MoveFacts f; f.state = "copying"; f.problem = "no such code"; return f; }());
  const std::string unknown_ended = mt::EndedText([] { mt::MoveFacts f; f.state = "failed"; f.problem = "no such code"; return f; }());
  Check(!unknown_waiting.empty() && !unknown_ended.empty(), "a code of a later version is still answered");
  Check(!mt::CardFor(mt::MoveFacts()).has_value(), "no move, no card");
  for (const std::string& state : States()) {
    for (const std::string& direction : Directions()) {
      for (const std::string& problem : Problems()) {
        for (int flags = 0; flags < 8; ++flags) {
          mt::MoveFacts f;
          f.state = state;
          f.direction = direction;
          f.problem = problem;
          f.can_cancel = flags & 1;
          f.can_dismiss = flags & 2;
          f.has_kit = flags & 4;
          const std::string where = state + "/" + direction + "/" + problem + "/" + std::to_string(flags);
          const auto card = mt::CardFor(f);
          Check(card.has_value(), where + ": a card");
          if (!card) continue;
          const bool over = mt::Over(state);
          Check(!card->title.empty() && !card->status.empty(), where + ": a title and a sentence");
          Plain(card->title, where);
          Plain(card->status, where);
          Plain(card->advice, where);
          if (!problem.empty() && state != "done") {
            Check(!card->advice.empty() && card->advice != unknown_waiting && card->advice != unknown_ended, where + ": its own sentence for the problem");
          }
          Check(Has(card->buttons, mt::Button::kCancel) == (!over && f.can_cancel), where + ": Cancel only while the move can be cancelled");
          Check(Has(card->buttons, mt::Button::kDismiss) == (over && f.can_dismiss), where + ": Dismiss only when nothing is left to do");
          const bool kit = state == "kit" && f.has_kit;
          Check(card->kit == kit, where + ": the kit is shown when it is at hand");
          Check(Has(card->buttons, mt::Button::kKitSaved) == kit && Has(card->buttons, mt::Button::kCopyKit) == kit && Has(card->buttons, mt::Button::kSaveKit) == kit,
                where + ": the kit buttons come with the kit");
          Check(!over || !Has(card->buttons, mt::Button::kRetry), where + ": nothing to try again once over");
          if (problem.empty()) Check(!Has(card->buttons, mt::Button::kRetry) && !Has(card->buttons, mt::Button::kAccountPage), where + ": nothing to mend");
          for (mt::Button button : card->buttons) {
            Check(std::count(card->buttons.begin(), card->buttons.end(), button) == 1, where + ": no button twice");
            Check(!mt::ButtonText(button).empty(), where + ": every button has a name");
            Plain(mt::ButtonText(button), where);
          }
          Check(card->progress == false || state == "copying", where + ": the bar is for copying");
          // What a sentence tells the person to do, the card lets them do.
          const std::string advice = Lower(card->advice);
          if (!over) Check(advice.find("try again") == std::string::npos || Has(card->buttons, mt::Button::kRetry), where + ": says try again with no button for it");
          Check(advice.find("check your account") == std::string::npos || Has(card->buttons, mt::Button::kAccountPage), where + ": says check your account with no way there");
        }
      }
    }
  }
  // What the person can do about each wait.
  for (const std::string& problem : Problems()) {
    const bool helps = !(problem.empty() || problem == "realm" || problem == "updateRequired" || problem == "notMember" || problem == "notFounder" || problem == "notTarget" ||
                         problem == "refused" || problem == "removing");
    Check(mt::TryAgainHelps("copying", problem) == helps, "try again for " + problem);
  }
  for (const char* state : {"checking", "cancelling"}) {
    Check(!mt::TryAgainHelps(state, "deviceLimit") && !mt::TryAgainHelps(state, "storageFull"), std::string("no room is not tried again while ") + state);
  }
  // A move that stands still does not say that the library is being copied; one that only lost its connection does.
  for (const char* state : {"starting", "preparing", "copying"}) {
    for (const std::string& problem : Problems()) {
      mt::MoveFacts f;
      f.state = state;
      f.direction = "upload";
      f.problem = problem;
      const bool goes_on = problem.empty() || problem == "offline" || problem == "unconfirmed" || problem == "unavailable" || problem == "refused" || problem == "timedOut" || problem == "store";
      Check((mt::CardFor(f)->status == "The move is waiting.") == !goes_on, std::string(state) + " with " + problem + ": waiting or going on");
      f.state = "switching";
      Check(mt::CardFor(f)->status != "The move is waiting.", "the last step is never only waiting");
    }
  }
  // The driver stops a move home itself when this Mac fills up: the card says so, keeps the figures and asks nothing of the person.
  mt::MoveFacts full;
  full.state = "cancelling";
  full.direction = "home";
  full.problem = "disk";
  full.need_bytes = 1900000000;
  full.free_bytes = 1200000000;
  const auto stopped = mt::CardFor(full);
  Check(stopped && stopped->advice == "This " CRESCENT_COMPUTER " ran out of free space, so the move is being cancelled. Moving your library here needs 1.9 GB of free space. This " CRESCENT_COMPUTER " has 1.2 GB free.",
        "a full disk that stops the move");
  Check(stopped && stopped->buttons.empty() && mt::NeedFor("cancelling", "disk") == crescent::MoveNeed::kNone, "a full disk that stops the move needs nothing");
  Check(mt::TryAgainHelps("cancelling", "offline") && mt::TryAgainHelps("cancelling", "account"), "a cancel that waits can be tried again");
}

void TextProgressAndSizes() {
  Check(mt::SizeText(0, false) == "0 MB" && mt::SizeText(-5, true) == "0 MB", "nothing");
  Check(mt::SizeText(1, true) == "1 MB" && mt::SizeText(1, false) == "0 MB", "what is needed is rounded up, what there is down");
  Check(mt::SizeText(512000000, false) == "512 MB", "MB below 1 GB");
  Check(mt::SizeText(999999999, false) == "999 MB" && mt::SizeText(999999999, true) == "1.0 GB", "the edge of a GB");
  Check(mt::SizeText(1900000000, true) == "1.9 GB" && mt::SizeText(1900000001, true) == "2.0 GB" && mt::SizeText(1299999999, false) == "1.2 GB", "one decimal in GB");
  Check(mt::SizeText(25000000000, false) == "25.0 GB", "decimal units");
  Check(mt::ProgressText(12, 40, 1200000000, 3400000000) == "12 of 40 files · 1.2 GB of 3.4 GB", "files and size");
  Check(mt::ProgressText(0, 1, 0, 5000000) == "0 of 1 file · 0 MB of 5 MB" && mt::ProgressText(1, 2, 0, 0) == "1 of 2 files" && mt::ProgressText(0, 0, 0, 0).empty(), "what is known");
  Check(mt::ProgressFraction(1, 2, 0, 0) == 0.5 && mt::ProgressFraction(1, 2, 3, 4) == 0.75 && mt::ProgressFraction(0, 0, 0, 0) == 0 && mt::ProgressFraction(1, 2, 9, 4) == 1,
        "by size, else by files, never past the end");
  mt::MoveFacts f;
  f.state = "copying";
  f.direction = "home";
  auto card = mt::CardFor(f);
  Check(card && !card->progress, "no bar before anything is counted");
  f.files_total = 40;
  f.files_done = 10;
  card = mt::CardFor(f);
  Check(card && card->progress && card->fraction == 0.25 && card->progress_text == "10 of 40 files", "a bar once it is");
  f.problem = "disk";
  f.need_bytes = 1900000000;
  f.free_bytes = 1200000000;
  Check(mt::WaitingText(f) == "Moving your library here needs 1.9 GB of free space. This " CRESCENT_COMPUTER " has 1.2 GB free. Free up some space, then try again.", "needed and free");
  f.free_bytes = 0;
  Check(mt::WaitingText(f).find("This " CRESCENT_COMPUTER " has 0 MB free.") != std::string::npos, "a full disk");
  f.free_bytes = -1;
  Check(mt::WaitingText(f).find("This " CRESCENT_COMPUTER " has") == std::string::npos, "free space unknown");
  f.need_bytes = 0;
  Check(mt::WaitingText(f) == "This " CRESCENT_COMPUTER " doesn’t have enough free space. Free up some space, then try again.", "no figures");
}

void TextOffers() {
  for (int bits = 0; bits < 512; ++bits) {
    for (const mt::CloudPlan plan : {mt::CloudPlan::kUnknown, mt::CloudPlan::kActive, mt::CloudPlan::kPending, mt::CloudPlan::kNone, mt::CloudPlan::kCheckFailed}) {
      mt::OfferFacts f;
      f.signed_in = bits & 1;
      f.cloud_available = bits & 2;
      f.hub_here = bits & 4;
      f.cloud_computer = bits & 8;
      f.hub_running = bits & 16;
      f.kit_unsaved = bits & 32;
      f.hub_move = bits & 64;
      f.move_kept = bits & 128;
      f.several_accounts = bits & 256;
      f.plan = plan;
      const std::string where = "offer " + std::to_string(bits) + "/" + std::to_string(static_cast<int>(plan));
      const auto offer = mt::OfferFor(f);
      const bool may = f.signed_in && !f.several_accounts && f.cloud_available && !f.hub_move && !f.move_kept &&
                       (f.hub_here ? f.hub_running && !f.kit_unsaved && plan == mt::CloudPlan::kActive : f.cloud_computer);
      Check((offer && offer->move) == may, where + ": offered exactly when it can start");
      if (!offer) continue;
      Check(!offer->text.empty() && (offer->direction == "upload" || offer->direction == "home"), where + ": says what it is");
      Plain(offer->text, where);
      // What is offered is not refused by the rules the start itself goes by.
      if (offer->move) {
        mt::StartFacts start;
        start.upload = offer->direction == "upload";
        start.one_account = f.signed_in && !f.several_accounts;
        start.hub_move = f.hub_move;
        start.move_kept = f.move_kept;
        start.hosts_hub = f.hub_here;
        start.hub_running = f.hub_running;
        start.cloud_computer = f.cloud_computer;
        Check(mt::MayStart(start) == mt::Refusal::kNone, where + ": the start accepts it");
      }
      Check(!offer->account_page || (f.hub_here && !f.several_accounts && !offer->move), where + ": the account page only where a plan is missing");
    }
  }
  Check(mt::CloudPlanFrom("active", "") == mt::CloudPlan::kActive && mt::CloudPlanFrom("pending", "") == mt::CloudPlan::kPending &&
            mt::CloudPlanFrom("none", "") == mt::CloudPlan::kNone && mt::CloudPlanFrom("", "offline") == mt::CloudPlan::kCheckFailed &&
            mt::CloudPlanFrom("", "failed") == mt::CloudPlan::kCheckFailed,
        "what the accounts service said");
  for (const char* direction : {"upload", "home"}) {
    const mt::Confirm confirm = mt::ConfirmMove(direction);
    Check(!confirm.title.empty() && confirm.lines.size() == 3 && confirm.button == mt::MoveButtonText(direction) && confirm.cancel == "Cancel", std::string("confirm ") + direction);
    Plain(confirm.title, direction);
    for (const std::string& line : confirm.lines) Plain(line, direction);
  }
  Check(mt::ConfirmMove("upload").lines[2].find("Recovery Kit stays the same") != std::string::npos, "the kit stays");
  Check(mt::ConfirmMove("home").lines[2].find("doesn’t cancel your plan") != std::string::npos, "the plan stays");
  for (const std::string& direction : Directions()) {
    const mt::Confirm confirm = mt::ConfirmSignOut(direction);
    Check(confirm.lines.size() == 2 && !confirm.lines[0].empty() && confirm.button == "Sign Out" && confirm.cancel == "Stay Signed In", "sign-out " + direction);
    Plain(confirm.title, direction);
    for (const std::string& line : confirm.lines) Plain(line, direction);
  }
}

void TextRefusals() {
  const std::string_view fallback = mt::StartRefusedText("no such code");
  Check(!fallback.empty(), "an unknown code is still answered");
  Check(mt::StartRefusedText("").empty(), "a start that went");
  std::vector<std::string> codes;
  for (const mt::Refusal refusal : {mt::Refusal::kSignedOut, mt::Refusal::kHubMove, mt::Refusal::kMoveKept, mt::Refusal::kNotHub, mt::Refusal::kHubNotRunning,
                                    mt::Refusal::kNotCloudComputer}) {
    codes.emplace_back(mt::RefusalName(refusal));
  }
  for (const char* driver : {"MOVE_IN_PROGRESS", "NOT_READY", "STORAGE", "DEVICE_REVOKED"}) codes.emplace_back(driver);
  for (const std::string& code : codes) {
    Check(!mt::StartRefusedText(code).empty() && mt::StartRefusedText(code) != fallback, "its own sentence for " + code);
    Plain(mt::StartRefusedText(code), code);
  }
  Plain(fallback, "fallback");
}

void TextNeedsAndStands() {
  using crescent::MoveNeed;
  for (const std::string& state : States()) {
    for (const std::string& problem : Problems()) {
      const MoveNeed need = mt::NeedFor(state, problem);
      const MoveNeed wanted = mt::Over(state)        ? MoveNeed::kNone
                              : problem == "account" ? MoveNeed::kSignIn
                              : problem == "disk"    ? (state == "cancelling" ? MoveNeed::kNone : MoveNeed::kDisk)
                              : state == "kit"       ? MoveNeed::kKit
                                                     : MoveNeed::kNone;
      Check(need == wanted, "the sidebar for " + state + "/" + problem);
    }
    Check(mt::CardStandsAlone(state, false), "stands alone until settled: " + state);
    Check(mt::CardStandsAlone(state, true) == !mt::Over(state), "the other cards are back once it is over: " + state);
  }
  Check(!mt::CardStandsAlone("idle", false) && !mt::CardStandsAlone("", true) && mt::NeedFor("idle", "disk") == MoveNeed::kNone, "no move");
  for (const MoveNeed need : {MoveNeed::kKit, MoveNeed::kDisk, MoveNeed::kSignIn}) {
    for (int bits = 0; bits < 8; ++bits) {
      crescent::SyncStatusFacts f;  // signed out, phone sync off, the Hub Mac, paused: the move's wait is told all the same
      f.move = need;
      f.cloud = bits & 1;
      f.hub_mac = bits & 2;
      f.paused = bits & 4;
      const crescent::SyncStatus status = crescent::SyncStatusOf(f);
      Check(status.kind == crescent::SyncStatusKind::kError && !status.word.empty() && status.word.size() <= 12, "a short word in the sidebar");
      const std::u16string end = u"Open Settings > Account.";
      Check(status.sentence.size() > end.size() && status.sentence.compare(status.sentence.size() - end.size(), end.size(), end) == 0, "and where to go");
      Check(status.sentence.find(u"Hub") == std::u16string::npos, "no Hub in it");
    }
  }
}

void TextQaLines() {
  auto facts = mt::ParseQaShow("show copying upload");
  Check(facts && facts->state == "copying" && facts->direction == "upload" && facts->problem.empty() && facts->can_cancel && !facts->can_dismiss && facts->files_total == 40,
        "show a copy");
  facts = mt::ParseQaShow("show copying home disk");
  Check(facts && facts->problem == "disk" && facts->need_bytes > facts->free_bytes, "show a full disk");
  facts = mt::ParseQaShow("show  kit home");
  Check(facts && facts->has_kit && facts->state == "kit", "show the kit");
  facts = mt::ParseQaShow("show failed - otherMove");
  Check(facts && facts->direction.empty() && facts->can_dismiss && !facts->can_cancel && facts->problem == "otherMove", "show an end");
  facts = mt::ParseQaShow("show off");
  Check(facts && facts->state == "idle", "show off");
  Check(!mt::ParseQaShow("show") && !mt::ParseQaShow("upload") && !mt::ParseQaShow(""), "other lines are not a show");
  for (const char* name : {"upload", "home", "accounts", "hubdown", "kitunsaved", "pending", "noplan", "checkfailed"}) {
    const auto offer_facts = mt::QaOfferFacts(name);
    Check(offer_facts && mt::OfferFor(*offer_facts).has_value(), std::string("offer ") + name);
  }
  Check(!mt::QaOfferFacts("off") && !mt::QaOfferFacts("nonsense"), "no other offer");
}
// END hosted-move-text-smoke

}  // namespace

int main() {
  TextEveryCard();
  TextProgressAndSizes();
  TextOffers();
  TextRefusals();
  TextNeedsAndStands();
  TextQaLines();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
