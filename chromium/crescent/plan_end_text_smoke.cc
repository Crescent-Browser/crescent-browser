// Copyright 2026 Crescent Authors. MIT License.
// The words and buttons of a Crescent Cloud plan that ends (plan_end_text.h): every case of the panel and of the Settings card says what it should, every code has its own sentence, and a
// button is there only where its call can be accepted. The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "crescent/plan_end_text.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN plan-end-text-smoke
namespace pt = crescent::plan_end;
namespace move_text = crescent::hosted_move;

std::string Lower(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}
// Words a person is not told, and a straight apostrophe where the screens use a curly one.
void Plain(const std::string& text, const std::string& where) {
  const std::string lower = Lower(text);
  for (const char* word : {"vault", "replica", "hosted", "booking", "price", "buy ", "subscribe", "upgrade", "checkout", "http", "$", "'"}) {
    Check(lower.find(word) == std::string::npos, where + ": says " + word + " in: " + text);
  }
}
// A sentence starts with a capital and ends.
void Sentence(const std::string& text, const std::string& where) {
  Plain(text, where);
  Check(!text.empty() && !(text.front() >= 'a' && text.front() <= 'z'), where + ": starts with a capital: " + text);
  Check(!text.empty() && (text.ends_with(".") || text.ends_with("…")), where + ": ends: " + text);
}
void TitleCase(const std::string& label, const std::string& where) {
  Plain(label, where);
  size_t start = 0;
  while (start < label.size()) {
    size_t end = label.find(' ', start);
    if (end == std::string::npos) end = label.size();
    const std::string word = label.substr(start, end - start);
    Check(word == "to" || word == "a" || !(word.front() >= 'a' && word.front() <= 'z'), where + ": Title Case: " + label);
    start = end + 1;
  }
}

bool Has(const std::vector<pt::Button>& buttons, pt::Action action) {
  return std::ranges::any_of(buttons, [action](const pt::Button& button) { return button.action == action; });
}
std::string Label(const std::vector<pt::Button>& buttons, pt::Action action) {
  for (const pt::Button& button : buttons) {
    if (button.action == action) return button.label;
  }
  return "";
}
std::string Actions(const std::vector<pt::Button>& buttons) {
  std::string out;
  for (const pt::Button& button : buttons) out += std::to_string(static_cast<int>(button.action)) + " ";
  return out;
}
bool Exactly(const std::vector<pt::Button>& buttons, const std::vector<pt::Action>& actions) {
  if (buttons.size() != actions.size()) return false;
  for (size_t i = 0; i < buttons.size(); ++i) {
    if (buttons[i].action != actions[i]) return false;
  }
  return true;
}
bool Says(const std::vector<std::string>& lines, const std::string& line) { return std::ranges::find(lines, line) != lines.end(); }

pt::Facts Case(const std::string& name) {
  const auto shown = pt::QaShown(name);
  Check(shown.has_value(), "a QA case named " + name);
  return shown ? shown->facts : pt::Facts();
}
pt::Panel PanelOf(const pt::Facts& facts, const std::string& where) {
  const auto panel = pt::PanelFor(facts);
  Check(panel.has_value(), where + ": a panel");
  return panel.value_or(pt::Panel());
}
pt::SettingsCard CardOf(const pt::Facts& facts, const std::string& where) {
  const auto card = pt::SettingsFor(facts);
  Check(card.has_value(), where + ": a card");
  return card.value_or(pt::SettingsCard());
}
std::string Line(const std::vector<std::string>& lines) {
  std::string all;
  for (const std::string& line : lines) all += (all.empty() ? "" : " | ") + line;
  return all;
}

// ---- The panel, case by case ----
void TextPanelCases() {
  using pt::Action;
  const std::string ready = "Crescent Browser will be ready when the move is done.";
  {
    const auto p = PanelOf(Case("moving"), "moving");
    Check(p.title == "Moving your library to this " CRESCENT_COMPUTER && p.lines == std::vector<std::string>{ready}, "moving: " + Line(p.lines));
    Check(p.progress && p.fraction > 0.3 && p.fraction < 0.4 && p.progress_text == "12 of 40 files · 1.2 GB of 3.4 GB" && p.buttons.empty(), "moving: the move's progress");
  }
  {
    const auto p = PanelOf(Case("moving-starting"), "starting");
    Check(p.title == "Moving your library to this " CRESCENT_COMPUTER && Says(p.lines, ready) && Says(p.lines, "Getting this " CRESCENT_COMPUTER " ready…") && !p.progress && p.buttons.empty(), "starting: " + Line(p.lines));
  }
  {
    auto f = Case("moving-waiting");
    const auto p = PanelOf(f, "waiting move");
    move_text::MoveFacts move = f.move;
    Check(Says(p.lines, ready) && Says(p.lines, move_text::WaitingText(move)), "a waiting move says what for: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kMoveRetry}) && p.buttons[0].label == "Try Again", "and has its Try Again: " + Actions(p.buttons));
    f.move.problem = "files";
    const auto files = PanelOf(f, "a damaged file");
    Check(Has(files.buttons, Action::kCancelMove) && Label(files.buttons, Action::kCancelMove) == "Cancel Move", "where the sentence says to cancel, there is the button");
    f.move.problem = "planEnded";
    Check(Has(PanelOf(f, "plan").buttons, Action::kAccountPage) && !Has(PanelOf(f, "plan").buttons, Action::kCancelMove), "the account page, and no cancel");
    f.move.problem = "";
    f.move.state = "switching";
    Check(Line(PanelOf(f, "switching").lines) == ready + " | Switching your library to this " CRESCENT_COMPUTER "…", "another step says which");
    f.move.state = "cancelling";
    Check(Line(PanelOf(f, "cancelling").lines) == "Cancelling the move…", "a move being closed is not waited for as done");
  }
  {
    const auto p = PanelOf(Case("moving-kit"), "kit");
    Check(p.kit && Says(p.lines, "Save your new Recovery Kit to go on with the move."), "kit: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kSaveKit, Action::kCopyKit, Action::kKitSaved}), "the same kit buttons: " + Actions(p.buttons));
  }
  {
    const auto p = PanelOf(Case("space"), "space");
    Check(p.title == "Not enough space on this " CRESCENT_COMPUTER && Line(p.lines) == "Moving your library here needs 1.9 GB of free space. This " CRESCENT_COMPUTER " has 1.2 GB free.", "space: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kChoose, Action::kSpaceRetry, Action::kLater}), "while the plan is paid: " + Actions(p.buttons));
    Check(p.buttons[0].label == "Choose Another Computer" && p.buttons[1].label == "Try Again" && p.buttons[2].label == "Later", "their names");
    const auto ended = PanelOf(Case("space-ended"), "space ended");
    Check(Exactly(ended.buttons, {Action::kChoose, Action::kSpaceRetry}), "no Later once it has ended: " + Actions(ended.buttons));
    auto f = Case("space-ended");
    f.view.need_bytes = 0;
    f.view.free_bytes = -1;
    f.view.problem = pt::Problem{"disk", "this", "This Mac", "macos", 3000000000, 1000000000, 1, false};
    Check(Says(PanelOf(f, "heard").lines, "Moving your library here needs 3.0 GB of free space. This " CRESCENT_COMPUTER " has 1.0 GB free."), "the figures the service keeps");
    f.view.problem.reset();
    f.view.error = "disk";
    const auto bare = PanelOf(f, "no figures");
    Check(Line(bare.lines) == "This " CRESCENT_COMPUTER " doesn’t have enough free space for your library." && bare.note.empty(), "with no figures, said once: " + Line(bare.lines));
  }
  {
    const auto p = PanelOf(Case("space-copy"), "space copy");
    Check(p.title == "Not enough space on this " CRESCENT_COMPUTER &&
              p.lines.size() == 2 &&
              p.lines[0] == "This " CRESCENT_COMPUTER " ran out of free space while moving your library. Nothing has changed: your library is still on Crescent Cloud.",
          "out of space while copying: " + Line(p.lines));
    Check(Has(p.buttons, Action::kChoose) && Has(p.buttons, Action::kSpaceRetry) && !Has(p.buttons, Action::kMoveRetry), "and what can be done");
    auto f = Case("space-copy");
    f.move.state = "failed";
    Check(PanelOf(f, "ended copy").title == "Not enough space on this " CRESCENT_COMPUTER, "also once the move has given up");
    f.view.need_bytes = 1900000000;
    f.view.free_bytes = 5000000000;
    Check(PanelOf(f, "room again").title == "Moving your library to this " CRESCENT_COMPUTER, "not once there is room again");
  }
  {
    const auto p = PanelOf(Case("moving-other"), "other");
    Check(Line(p.lines) == "Your library is moving to Mac mini." && p.buttons.empty(), "another computer moves it: " + Line(p.lines));
    auto f = Case("moving-other");
    f.view.moving_name.clear();
    f.view.target.reset();
    Check(Line(PanelOf(f, "unnamed").lines) == "Your library is moving to another computer.", "without its name");
  }
  {
    const auto p = PanelOf(Case("waiting"), "waiting");
    Check(Line(p.lines) == "Waiting for Mac mini to take your library.", "waiting: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kClaim}) && p.buttons[0].label == "Make This " CRESCENT_COMPUTER " My Hub Instead", "and this " CRESCENT_COMPUTER " may take it instead");
    auto f = Case("waiting");
    f.view.can_claim = false;
    Check(PanelOf(f, "cannot claim").buttons.empty(), "unless it cannot");
    f.view.target->id.clear();
    const auto gone = PanelOf(f, "gone");
    Check(Says(gone.lines, "Mac mini isn’t signed in any more.") && Exactly(gone.buttons, {Action::kChoose}), "a computer that signed out is not waited for alone");
    const auto full = PanelOf(Case("waiting-space"), "waiting space");
    Check(Says(full.lines, "Mac mini doesn’t have enough space for your library.") && Has(full.buttons, Action::kClaim) && Has(full.buttons, Action::kChoose),
          "the chosen one has no room: " + Line(full.lines));
  }
  {
    const auto p = PanelOf(Case("nobody"), "nobody");
    Check(p.title == "Your Crescent Cloud plan has ended" && Line(p.lines) == "Your library is waiting on Crescent Cloud until 14 April 2027.", "nobody: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kClaim}) && p.buttons[0].label == "Make This " CRESCENT_COMPUTER " My Hub", "this " CRESCENT_COMPUTER " may");
    Check(Line(PanelOf(Case("nobody-no-date"), "no date").lines) == "Your library is waiting on Crescent Cloud until about 90 days after the plan ended.", "without a date");
    auto f = Case("nobody");
    f.view.can_claim = false;
    const auto other = PanelOf(f, "cannot claim");
    Check(Exactly(other.buttons, {Action::kChoose}) && other.buttons[0].label == "Choose a Computer", "else another one can be chosen");
  }
  {
    const auto p = PanelOf(Case("held"), "held");
    Check(p.title == "The move to this " CRESCENT_COMPUTER " stopped" && Line(p.lines) == "The move to this " CRESCENT_COMPUTER " was cancelled.", "held: " + Line(p.lines));
    Check(Exactly(p.buttons, {Action::kSpaceRetry, Action::kChoose}), "try again or choose: " + Actions(p.buttons));
    const auto sign = PanelOf(Case("sign-in"), "sign in");
    Check(sign.title == "Sign in again" && Line(sign.lines).find("Sign out, then sign in.") != std::string::npos, "sign in again: " + Line(sign.lines));
    Check(Exactly(sign.buttons, {Action::kSignOut}) && sign.buttons[0].label == "Sign Out", "with Sign Out");
  }
  {
    const auto p = PanelOf(Case("offline"), "offline");
    Check(Says(p.lines, "This " CRESCENT_COMPUTER " can’t reach Crescent Cloud. Check your internet connection."), "offline says so: " + Line(p.lines));
    Check(Says(p.lines, "Your library is waiting on Crescent Cloud until 14 April 2027."), "under what was kept");
    Check(Exactly(p.buttons, {Action::kRead}) && p.buttons[0].label == "Try Again", "and reads again: " + Actions(p.buttons));
    auto f = Case("space");
    f.view.from_disk = f.view.unreachable = true;
    Check(Exactly(PanelOf(f, "offline space").buttons, {Action::kSpaceRetry}), "one Try Again, the one that looks at the disk");
    f.view.unreachable = false;
    Check(!Says(PanelOf(f, "from disk").lines, std::string(pt::kUnreachableText)), "not before the service was asked");
    f = Case("moving-waiting");
    f.view.from_disk = f.view.unreachable = true;
    const auto moving = PanelOf(f, "offline move");
    Check(!Says(moving.lines, std::string(pt::kUnreachableText)) && Exactly(moving.buttons, {Action::kRead}), "a move that says it already is not said twice");
  }
  {
    Check(!pt::PanelFor(Case("deleted")).has_value(), "a deleted library blocks nothing");
    auto f = Case("nobody");
    f.view.block = false;
    Check(!pt::PanelFor(f).has_value(), "no block, no panel");
    f.view.block = true;
    f.view.known = false;
    Check(!pt::PanelFor(f).has_value(), "nothing known, no panel");
    f.view.known = true;
    f.view.signed_in = false;
    Check(!pt::PanelFor(f).has_value(), "signed out, no panel");
  }
  {  // After a choice.
    auto f = Case("waiting");
    f.view.error = "changed";
    Check(PanelOf(f, "changed").note == "Mac mini was chosen a moment ago.", "somebody else chose first");
    Check(pt::ChosenText("Mac mini") == "Your library will move to Mac mini the next time Crescent Browser runs there.", "chosen");
    Check(!pt::ChosenText("").empty(), "chosen, unnamed");
  }
}

// ---- The list ----
void TextList() {
  auto f = Case("choose");
  const auto list = pt::ListFor(f);
  Check(list.title == "Choose another computer" && list.empty.empty() && list.rows.size() == 2, "the others, not this one");
  Check(list.rows.size() == 2 && list.rows[0].name == "Mac mini" && list.rows[0].id == "mini" && list.rows[0].detail == "Mac · last used 18 December 2026" && list.rows[1].name == "MacBook Air",
        "the most recently seen first");
  f.view.choices[2].last_seen_at = 9;
  Check(pt::ListFor(f).rows[0].name == "MacBook Air" && pt::ListFor(f).rows[0].detail == "Mac · last used 2 December 2026", "whatever their order, with their own dates");
  f.view.choices[1].platform = "windows";
  f.view.choices[2].platform = "linux";
  f.used_on.clear();
  const auto other = pt::ListFor(f);
  Check(other.rows.size() == 2 && other.rows[0].detail == "Linux computer" && other.rows[1].detail == "PC", "kinds, without dates");
  Check(pt::KindText("macos") == "Mac" && pt::KindText("") == "Computer", "kinds");
  const auto none = pt::ListFor(Case("choose-none"));
  Check(none.rows.empty() && none.empty ==
                                 "None of your other computers syncs with Crescent Cloud right now. Open Crescent Browser on another computer and sign in, then choose it here.",
        "none to choose: " + none.empty);
  for (const std::string_view label : {pt::kChooseRow, pt::kBack, pt::kTryAgain, pt::kChooseAnother, pt::kChooseOne}) TitleCase(std::string(label), "label");
}

// ---- Settings ----
void TextSettingsCases() {
  using pt::Action;
  {
    const auto c = CardOf(Case("planned-target"), "planned");
    Check(Line(c.lines) == "Your Crescent Cloud plan ends on 14 January 2027. Your library moves to Mac mini then." && c.buttons.empty(), "planned: " + Line(c.lines));
    Check(Line(CardOf(Case("planned-here"), "here").lines) == "Your Crescent Cloud plan ends on 14 January 2027. Your library moves to this " CRESCENT_COMPUTER " then.", "to this " CRESCENT_COMPUTER);
    const auto none = CardOf(Case("planned-none"), "none");
    Check(Line(none.lines) == "Your Crescent Cloud plan ends on 14 January 2027. Make this " CRESCENT_COMPUTER " your Hub before then.", "no computer: " + Line(none.lines));
    Check(Exactly(none.buttons, {Action::kClaim}) && none.buttons[0].label == "Make This " CRESCENT_COMPUTER " My Hub", "with the button");
    auto f = Case("planned-none");
    f.view.can_claim = false;
    const auto cannot = CardOf(f, "cannot");
    Check(Line(cannot.lines) == "Your Crescent Cloud plan ends on 14 January 2027. Choose a computer to be your Hub before then." && Exactly(cannot.buttons, {Action::kChoose}),
          "another computer then: " + Line(cannot.lines));
    f.view.of_library = false;
    const auto stranger = CardOf(f, "stranger");
    Check(Line(stranger.lines) == "Your Crescent Cloud plan ends on 14 January 2027." && stranger.buttons.empty(), "a computer that never synced only hears it");
    f.ends_on.clear();
    Check(Line(CardOf(f, "no date").lines) == "Your Crescent Cloud plan is ending.", "without a date");
  }
  {
    const auto here = CardOf(Case("planned-space"), "space");
    Check(Line(here.lines) == "This " CRESCENT_COMPUTER " doesn’t have enough space for your library. Your plan ends on 14 January 2027.", "this " CRESCENT_COMPUTER " has no room: " + Line(here.lines));
    Check(Exactly(here.buttons, {Action::kChoose, Action::kSpaceRetry}), "choose or try again: " + Actions(here.buttons));
    auto f = Case("planned-target");
    f.view.problem = pt::Problem{"disk", "mini", "Mac mini", "macos", 2, 1, 1, true};
    const auto other = CardOf(f, "other space");
    Check(Line(other.lines) == "Mac mini doesn’t have enough space for your library. Your plan ends on 14 January 2027." && Exactly(other.buttons, {Action::kChoose}),
          "another has none: " + Line(other.lines));
  }
  {
    const auto hub = CardOf(Case("moved-hub"), "moved hub");
    Check(Line(hub.lines) == "Your library is on this " CRESCENT_COMPUTER " now." && Exactly(hub.buttons, {Action::kResume}) && hub.buttons[0].label == "Move Back to Crescent Cloud", "on the Hub only the way back");
    const auto other = CardOf(Case("moved"), "moved");
    Check(Line(other.lines) == "Syncing through Mac mini." && Exactly(other.buttons, {Action::kResume}), "elsewhere: " + Line(other.lines));
    const auto ended = CardOf(Case("resume-ended"), "resume ended");
    Check(ended.note == "Your Crescent Cloud subscription has ended. Check your account page." && Has(ended.buttons, Action::kAccountPage) &&
              Label(ended.buttons, Action::kAccountPage) == "Open Account Page",
          "a plan that cannot be resumed is the account page's: " + ended.note);
    auto f = Case("moved");
    f.view.error = "noSubscription";
    Check(Has(CardOf(f, "no subscription").buttons, Action::kAccountPage), "and one there is none of");
    f.view.error.clear();
    f.view.hub.reset();
    f.view.moved_to = pt::MovedTo{"mini", "MacBook Air", 1};
    Check(Line(CardOf(f, "moved to").lines) == "Syncing through MacBook Air.", "the computer it moved to");
  }
  {
    Check(Line(CardOf(Case("returning-hub"), "returning").lines) == "Moving your library back to Crescent Cloud…", "returning");
    const auto retry = CardOf(Case("returning-retry"), "retry");
    Check(Line(retry.lines) == "Crescent Cloud can’t take your library yet. This " CRESCENT_COMPUTER " keeps syncing your devices." && Exactly(retry.buttons, {Action::kSpaceRetry, Action::kCancelPlan}),
          "retrying: " + Line(retry.lines) + Actions(retry.buttons));
    Check(Line(CardOf(Case("returning"), "returning other").lines) == "Syncing through Mac mini until your library is back on Crescent Cloud.", "elsewhere while it returns");
    auto f = Case("returning-hub");
    f.move.state = "failed";
    f.move.direction = "upload";
    f.move.can_dismiss = true;
    const auto failed = CardOf(f, "failed upload");
    Check(Says(failed.lines, "Crescent Cloud can’t take your library yet. This " CRESCENT_COMPUTER " keeps syncing your devices.") && !Has(failed.buttons, Action::kSpaceRetry),
          "a move back that failed is tried again by itself");
  }
  {
    const auto c = CardOf(Case("cancel"), "cancel");
    Check(Line(c.lines) == "Your library is on Crescent Cloud." && Exactly(c.buttons, {Action::kCancelPlan}) && c.buttons[0].label == "Cancel Crescent Cloud…", "a plan that renews can be cancelled");
    const auto failed = CardOf(Case("cancel-failed"), "cancel failed");
    Check(failed.note == "Your library is on this " CRESCENT_COMPUTER " now, but the subscription couldn’t be cancelled. Try again." && Exactly(failed.buttons, {Action::kCancelAgain}) &&
              failed.buttons[0].label == "Try Again",
          "moved but not cancelled: " + failed.note);
    const auto first = CardOf(Case("move-first"), "move first");
    Check(first.note == "Your library is on Mac mini. Cancel from that computer or the account page." && Has(first.buttons, Action::kAccountPage), "move first: " + first.note);
    auto f = Case("cancel");
    f.view.wish = "cancel";
    const auto wish = CardOf(f, "wish");
    Check(Line(wish.lines) == "Your library is moving to this " CRESCENT_COMPUTER " first, then your subscription is cancelled." && wish.buttons.empty(), "asked, and coming: " + Line(wish.lines));
    f.view.wish.clear();
    f.view.cloud_computer = false;
    Check(!pt::SettingsFor(f).has_value(), "not from a computer that does not sync through Crescent Cloud");
    f.view.cloud_computer = true;
    f.view.hosted = false;
    Check(!pt::SettingsFor(f).has_value(), "nor where no plan is known to renew");
    f.view.hosted = true;
    f.view.from_disk = true;
    Check(!pt::SettingsFor(f).has_value(), "nor on an answer from disk");
    f = Case("cancel");
    f.view.error = "disk";
    f.view.need_bytes = 1900000000;
    f.view.free_bytes = 1200000000;
    Check(CardOf(f, "cancel disk").note == "Moving your library here needs 1.9 GB of free space. This " CRESCENT_COMPUTER " has 1.2 GB free.", "no room to bring it here");
  }
  {
    const auto c = CardOf(Case("deleted"), "deleted");
    Check(Line(c.lines) == "Crescent Cloud deleted your library after your plan ended. This " CRESCENT_COMPUTER " still has its own copy." && c.buttons.empty(), "deleted: " + Line(c.lines));
    auto f = Case("deleted");
    f.view.of_library = false;
    Check(Line(CardOf(f, "deleted stranger").lines) == "Crescent Cloud deleted your library after your plan ended.", "no copy is claimed where there is none");
    f = Case("planned-target");
    f.move.state = "copying";
    f.move.direction = "home";
    Check(!pt::SettingsFor(f).has_value(), "a move's card stands alone");
    f.move.state = "failed";
    f.move.can_dismiss = false;
    Check(!pt::SettingsFor(f).has_value(), "until it is settled");
    f.move.can_dismiss = true;
    Check(pt::SettingsFor(f).has_value(), "then both show");
    f = Case("planned-target");
    f.view.sign_in_again = true;
    Check(Line(CardOf(f, "sign in").lines) == "Sign out and sign in again, so that this " CRESCENT_COMPUTER " can keep up with your Crescent Cloud plan.", "sign in again");
    f = Case("planned-none");
    f.view.from_disk = f.view.unreachable = true;
    const auto offline = CardOf(f, "offline");
    Check(Says(offline.lines, std::string(pt::kUnreachableText)) && Exactly(offline.buttons, {Action::kRead}), "offline: " + Line(offline.lines) + Actions(offline.buttons));
    f = pt::Facts();
    f.view.signed_in = f.view.known = true;
    Check(!pt::SettingsFor(f).has_value(), "a plan that runs and was never on Crescent Cloud says nothing");
  }
}

void TextConfirm() {
  auto f = Case("cancel");
  const auto confirm = pt::ConfirmCancel(f);
  Check(confirm.title == "Cancel Crescent Cloud?" &&
            Line(confirm.lines) ==
                "Your plan stays paid until 14 January 2027. Your library moves to this " CRESCENT_COMPUTER " first, then your subscription is cancelled. This " CRESCENT_COMPUTER " becomes your Hub.",
        "the question: " + Line(confirm.lines));
  Check(confirm.button == "Cancel Crescent Cloud" && confirm.cancel == "Keep Crescent Cloud", "its buttons");
  f.ends_on.clear();
  Check(Line(pt::ConfirmCancel(f).lines) == "Your library moves to this " CRESCENT_COMPUTER " first, then your subscription is cancelled. This " CRESCENT_COMPUTER " becomes your Hub.", "without the date");
  f.view.hosts_hub = true;
  Check(Line(pt::ConfirmCancel(f).lines) == "Your library stays on this " CRESCENT_COMPUTER ", and your subscription is cancelled.", "on the Hub nothing moves");
  for (const std::string& line : pt::ConfirmCancel(f).lines) Sentence(line, "confirm");
}

// ---- Codes ----
std::vector<std::string> AllCodes() {
  std::vector<std::string> codes;
  // Everything CodeFor answers with.
  codes.push_back(pt::CodeFor(0, ""));
  for (const char* error : {"claim_changed", "nothing_to_move", "not_syncing", "invalid_target", "unknown_computer", "not_target", "later_unavailable", "move_first", "not_resumable",
                            "no_subscription", "subscription_ended", "computer_session_required", "billing_unavailable", "anything else"}) {
    codes.push_back(pt::CodeFor(409, error));
  }
  codes.push_back(pt::CodeFor(404, "x"));
  codes.push_back(pt::CodeFor(429, "x"));
  // Cancelling, and the engine's own.
  codes.push_back(pt::JudgeCancel(503, "billing_unavailable", false, "", "me", false, true).code);
  for (const char* code : {"busy", "signedOut", "disk", "moving"}) codes.push_back(code);
  // Judge, over every problem of the move's driver (hosting_move.h) in each way a move can end.
  const std::vector<std::string> problems = {"", "offline", "unconfirmed", "disk", "planEnded", "deviceLimit", "storageFull", "account", "realm", "updateRequired", "store", "files",
                                             "membership", "otherMove", "notMember", "notFounder", "notTarget", "unavailable", "refused", "timedOut", "pinMismatch", "conflict",
                                             "replica", "removing"};
  for (const std::string& problem : problems) {
    codes.push_back(problem);
    for (const char* state : {"done", "cancelled", "failed"}) {
      for (const char* direction : {"home", "upload"}) codes.push_back(pt::Judge(direction, state, problem, "").code);
    }
  }
  // Why a move would not start.
  for (int refusal = 0; refusal <= static_cast<int>(move_text::Refusal::kNotCloudComputer); ++refusal) {
    codes.push_back(std::string(move_text::RefusalName(static_cast<move_text::Refusal>(refusal))));
  }
  std::erase(codes, std::string());
  return codes;
}
void TextCodes() {
  const pt::View view = Case("waiting").view;
  const std::vector<std::string> codes = AllCodes();
  const std::set<std::string> unique(codes.begin(), codes.end());
  const std::string general = pt::CodeText("a code of a later version", view);
  Sentence(general, "unknown code");
  Check(pt::CodeText("", view).empty(), "no code, nothing said");
  std::set<std::string> said;
  for (const std::string& code : unique) {
    const std::string text = pt::CodeText(code, view);
    Sentence(text, "code " + code);
    Check(text != general, "its own sentence: " + code);
    said.insert(text);
    if (Lower(text).find("try again") != std::string::npos) Check(code == "movedNotCancelled", "only one choice says try again, and has the button: " + code);
  }
  Check(unique.size() > 40 && said.size() == unique.size(), "each its own: " + std::to_string(said.size()) + " of " + std::to_string(unique.size()));
  pt::View bare;
  Check(pt::CodeText("changed", bare).find("was chosen") == std::string::npos && !pt::CodeText("changed", bare).empty(), "changed, with no name to say");
  Check(pt::CodeText("moveFirst", bare) == "Your library is on another computer. Cancel from that computer or the account page.", "move first, unnamed");
  for (const char* code : {"noSubscription", "subscriptionEnded", "moveFirst"}) Check(pt::AccountPageHelps(code), std::string("the account page: ") + code);
  Check(!pt::AccountPageHelps("offline") && !pt::AccountPageHelps("disk"), "not for everything");
}

// ---- The sidebar ----
void TextSidebar() {
  using crescent::PlanNeed;
  Check(pt::NeedFor(Case("planned-none").view) == PlanNeed::kChoose, "no computer chosen");
  Check(pt::NeedFor(Case("planned-space").view) == PlanNeed::kSpace, "no room");
  Check(pt::NeedFor(Case("planned-target").view) == PlanNeed::kNone && pt::NeedFor(Case("planned-here").view) == PlanNeed::kNone, "it goes by itself");
  pt::View v = Case("planned-none").view;
  v.sign_in_again = true;
  Check(pt::NeedFor(v) == PlanNeed::kSignIn, "sign in again");
  v.sign_in_again = false;
  v.of_library = false;
  Check(pt::NeedFor(v) == PlanNeed::kNone, "not this computer's business");
  pt::View covered = Case("planned-none").view;
  covered.block = true;
  Check(pt::NeedFor(covered) == PlanNeed::kNone, "a blocked browser has its panel");
  Check(pt::NeedFor(Case("cancel").view) == PlanNeed::kNone && pt::NeedFor(Case("moved").view) == PlanNeed::kNone && pt::NeedFor(Case("deleted").view) == PlanNeed::kNone, "nothing to do");
  Check(pt::NeedFor(pt::View()) == PlanNeed::kNone, "nothing known");
  for (const PlanNeed need : {PlanNeed::kChoose, PlanNeed::kSpace, PlanNeed::kSignIn}) {
    for (int bits = 0; bits < 8; ++bits) {
      crescent::SyncStatusFacts f;
      f.plan = need;
      f.cloud = bits & 1;
      f.hub_mac = bits & 2;
      f.paused = bits & 4;
      const crescent::SyncStatus status = crescent::SyncStatusOf(f);
      Check(status.kind == crescent::SyncStatusKind::kError && !status.word.empty() && status.word.size() <= 12, "a short word in the sidebar");
      const std::u16string end = u"Open Settings > Account.";
      Check(status.sentence.size() > end.size() && status.sentence.compare(status.sentence.size() - end.size(), end.size(), end) == 0, "and where to go");
      f.move = crescent::MoveNeed::kDisk;
      Check(crescent::SyncStatusOf(f).word == u"Disk full", "a move's wait comes first");
    }
  }
}

// ---- The QA cases ----
void TextQaCases() {
  for (const std::string_view name : pt::kQaShowNames) {
    const std::string where = "show " + std::string(name);
    const auto shown = pt::QaShown(name);
    Check(shown.has_value(), where);
    if (!shown) continue;
    const bool panel = pt::PanelFor(shown->facts).has_value();
    Check(panel == shown->facts.view.block && (panel || pt::SettingsFor(shown->facts).has_value()), where + ": draws a panel or a card");
    Check(shown->list == (name == "choose" || name == "choose-none"), where + ": the list");
    for (const pt::Computer& computer : shown->facts.view.choices) {
      Check(computer.name == "This Mac" || computer.name == "Mac mini" || computer.name == "MacBook Air", where + ": made-up names");
    }
  }
  Check(!pt::QaShown("off").has_value() && !pt::QaShown("nonsense").has_value() && !pt::QaShown("").has_value(), "no other case");
}

// ---- Anything the service and the move could say together ----
void TextEverything() {
  using pt::Action;
  uint32_t seed = 20261218;
  const auto next = [&seed](uint32_t below) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % below;
  };
  const auto pick = [&next](const std::vector<std::string>& from) { return from[next(static_cast<uint32_t>(from.size()))]; };
  const std::vector<std::string> codes = AllCodes();
  int panels = 0, cards = 0;
  for (int i = 0; i < 30000; ++i) {
    pt::Facts f;
    pt::View& v = f.view;
    v.signed_in = next(20) != 0;
    v.known = next(20) != 0;
    v.of_library = next(4) != 0;
    v.cloud_computer = v.of_library && next(3) != 0;
    v.phase = pick({"none", "planned", "ended", "returning", "moved", "deleted"});
    v.action = pick({"none", "none", "move", "move", "upload", "start-hub"});
    v.block = next(2) != 0;
    v.hosted = next(2) != 0;
    v.hosts_hub = next(4) == 0;
    v.this_computer = next(10) == 0 ? "" : "this";
    const std::string who = pick({"", "this", "mini", "gone"});
    if (!who.empty()) {
      v.target = pt::Target{who == "gone" ? "" : who, next(6) == 0 ? "" : "Mac mini", "macos", "", 1, true};
      v.target_here = who == "this";
    }
    if (next(4) == 0) v.problem = pt::Problem{"disk", pick({"this", "mini"}), "Mac mini", "macos", static_cast<int64_t>(next(2)) * 3000000000, 1000000000, 1, next(2) != 0};
    if (next(8) == 0) {
      v.moving = pt::Moving{pick({"this", "mini"}), pick({"to-personal", "to-cloud"}), true, false, false, ""};
      v.moving_here = v.moving->computer == "this";
      v.moving_name = v.moving_here ? "This Mac" : "Mac mini";
    }
    if (next(2)) v.choices = {pt::Computer{"this", "This Mac", "macos", 1, true, true}, pt::Computer{"mini", "Mac mini", "macos", 2, true, true}};
    v.can_claim = next(2) != 0;
    v.sign_in_again = next(10) == 0;
    v.from_disk = next(4) == 0;
    v.unreachable = v.from_disk && next(2) != 0;
    if (next(10) == 0) v.wish = "cancel";
    if (next(4) == 0) v.error = pick(codes);
    if (next(5) == 0) v.held = pick({"cancelled", "notMember", "notFounder", "unavailable"});
    if (next(4) == 0) {
      v.need_bytes = 2000000000;
      v.free_bytes = static_cast<int64_t>(next(2)) * 3000000000;
    }
    if (next(2)) f.ends_on = "14 January 2027";
    if (next(2)) f.remove_on = "14 April 2027";
    if (next(2)) {
      f.move.state = pick({"starting", "preparing", "copying", "kit", "switching", "checking", "finishing", "cancelling", "done", "cancelled", "failed"});
      f.move.direction = pick({"home", "home", "upload", ""});
      f.move.problem = next(2) ? std::string() : pick({"offline", "unconfirmed", "disk", "planEnded", "deviceLimit", "storageFull", "account", "realm", "updateRequired", "store", "files",
                                                        "membership", "otherMove", "notMember", "notFounder", "notTarget", "unavailable", "refused", "timedOut", "pinMismatch",
                                                        "conflict", "replica", "removing", "later"});
      f.move.can_cancel = next(2) != 0;
      f.move.can_dismiss = move_text::Over(f.move.state) && next(2) != 0;
      f.move.has_kit = f.move.state == "kit" && next(2) != 0;
      f.move.need_bytes = next(2) ? 1900000000 : 0;
      f.move.free_bytes = 1200000000;
    }
    const std::string where = "facts " + std::to_string(i) + " " + v.phase + "/" + v.action + "/" + f.move.state + "/" + f.move.problem;
    const auto check = [&](const std::vector<std::string>& lines, const std::string& note, const std::vector<pt::Button>& buttons) {
      std::set<std::string> seen;
      for (const std::string& line : lines) {
        Sentence(line, where);
        Check(seen.insert(line).second, where + ": said twice: " + line);
      }
      if (!note.empty()) Sentence(note, where);
      std::set<std::string> labels;
      for (const pt::Button& button : buttons) {
        TitleCase(button.label, where);
        Check(!button.label.empty() && labels.insert(button.label).second, where + ": two buttons named " + button.label);
      }
      const bool asks = Lower(note).find("try again") != std::string::npos ||
                        std::ranges::any_of(lines, [](const std::string& line) { return Lower(line).find("try again") != std::string::npos; });
      Check(!asks || labels.count("Try Again"), where + ": says try again without the button: " + Line(lines) + " / " + note);
      // A button is there only where its call can be accepted.
      const bool ending = v.phase == "planned" || v.phase == "ended" || v.block;
      if (Has(buttons, Action::kClaim)) Check(v.can_claim && !v.unreachable && ending, where + ": claim");
      if (Has(buttons, Action::kChoose)) Check(!v.unreachable && ending && (!v.hosts_hub || v.block), where + ": choose");
      if (Has(buttons, Action::kLater)) Check(v.phase == "planned" && (v.target_here || v.moving_here) && !v.unreachable, where + ": later");
      if (Has(buttons, Action::kSignOut)) Check(v.sign_in_again, where + ": sign out");
      if (Has(buttons, Action::kRead)) Check(v.unreachable, where + ": read");
      if (Has(buttons, Action::kMoveRetry)) Check(move_text::TryAgainHelps(f.move.state, f.move.problem) && !v.unreachable, where + ": the move's retry");
      if (Has(buttons, Action::kSaveKit) || Has(buttons, Action::kCopyKit) || Has(buttons, Action::kKitSaved))
        Check(f.move.state == "kit" && f.move.has_kit, where + ": the kit's buttons");
      if (Has(buttons, Action::kCancelMove)) Check(f.move.can_cancel && f.move.problem == "files", where + ": cancel the move");
      if (Has(buttons, Action::kResume)) Check(v.phase == "moved", where + ": move back");
      if (Has(buttons, Action::kCancelPlan)) Check(pt::MayCancel(v) && (v.hosted || v.hosts_hub) && !v.from_disk && v.wish.empty(), where + ": cancel the plan");
      if (Has(buttons, Action::kCancelAgain)) Check(v.error == "movedNotCancelled", where + ": cancel again");
    };
    if (const auto panel = pt::PanelFor(f)) {
      ++panels;
      Check(v.signed_in && v.known && v.block, where + ": a panel only when blocked");
      Check(!panel->title.empty() && !panel->lines.empty(), where + ": a title and a sentence");
      Plain(panel->title, where);
      check(panel->lines, panel->note, panel->buttons);
      Check(!Has(panel->buttons, Action::kResume) && !Has(panel->buttons, Action::kCancelPlan) && !Has(panel->buttons, Action::kCancelAgain), where + ": Settings' buttons stay there");
    } else {
      Check(!(v.signed_in && v.known && v.block), where + ": blocked without a panel");
    }
    if (const auto card = pt::SettingsFor(f)) {
      ++cards;
      Check(v.signed_in && v.known && !move_text::CardStandsAlone(f.move.state, f.move.can_dismiss), where + ": no card beside a move's");
      Check(!card->lines.empty() || !card->note.empty() || !card->buttons.empty(), where + ": an empty card");
      check(card->lines, card->note, card->buttons);
      if (!v.of_library && !v.hosts_hub) Check(!Has(card->buttons, Action::kClaim) && !Has(card->buttons, Action::kChoose) && !Has(card->buttons, Action::kSpaceRetry),
                               where + ": a computer that never synced only reads");
    }
  }
  Check(panels > 4000 && cards > 4000, "both were drawn often: " + std::to_string(panels) + ", " + std::to_string(cards));
}
// END plan-end-text-smoke

}  // namespace

int main() {
  TextPanelCases();
  TextList();
  TextSettingsCases();
  TextConfirm();
  TextCodes();
  TextSidebar();
  TextQaCases();
  TextEverything();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
