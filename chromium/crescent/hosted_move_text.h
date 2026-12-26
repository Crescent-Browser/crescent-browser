// Copyright 2026 Crescent Authors. MIT License.
// What the screens say about moving the whole library to Crescent Cloud and back (hosted_move.h): the offer to start, the confirmation, the card of a move under way or just over,
// why a move could not start, and what the sidebar says when a move needs the person. Every sentence and every choice of button is made here; settings_view.cc only lays them out.
// No Chromium types, so that hosted_move_text_smoke checks every state, direction and problem without a browser.
#ifndef CRESCENT_HOSTED_MOVE_TEXT_H_
#define CRESCENT_HOSTED_MOVE_TEXT_H_

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/computer_word.h"
#include "crescent/hosted_move_policy.h"
#include "crescent/sync_status_policy.h"

namespace crescent::hosted_move {

// The direction's own words; `neither` when the record cannot say (a move kept by a newer version).
inline std::string_view ByDirection(std::string_view direction, std::string_view upload, std::string_view home, std::string_view neither) {
  return direction == "upload" ? upload : direction == "home" ? home : neither;
}

// ---- Sizes and progress ----
// As macOS shows them: decimal units, one decimal in GB, whole MB below 1 GB. What is needed is rounded up and what there is down, so that the two never read as equal.
inline std::string SizeText(int64_t bytes, bool up) {
  if (bytes < 0) bytes = 0;
  const int64_t mb = bytes / 1000000 + (up && bytes % 1000000 ? 1 : 0);
  char text[64];
  if (mb < 1000) {
    snprintf(text, sizeof(text), "%lld MB", static_cast<long long>(mb));
  } else {
    const int64_t tenths = bytes / 100000000 + (up && bytes % 100000000 ? 1 : 0);
    snprintf(text, sizeof(text), "%lld.%lld GB", static_cast<long long>(tenths / 10), static_cast<long long>(tenths % 10));
  }
  return text;
}
inline std::string ProgressText(int64_t files_done, int64_t files_total, int64_t bytes_done, int64_t bytes_total) {
  std::string text;
  if (files_total > 0)
    text = std::to_string(files_done) + " of " + std::to_string(files_total) + (files_total == 1 ? " file" : " files");
  if (bytes_total > 0)
    text += (text.empty() ? std::string() : std::string(" · ")) + SizeText(bytes_done, false) + " of " + SizeText(bytes_total, false);
  return text;
}
inline double ProgressFraction(int64_t files_done, int64_t files_total, int64_t bytes_done, int64_t bytes_total) {
  const int64_t done = bytes_total > 0 ? bytes_done : files_done;
  const int64_t total = bytes_total > 0 ? bytes_total : files_total;
  if (total <= 0 || done <= 0) return 0;
  return done >= total ? 1 : static_cast<double>(done) / static_cast<double>(total);
}

// ---- The card of a kept move ----
struct MoveFacts {
  std::string state = "idle", direction, problem;
  int64_t files_done = 0, files_total = 0, bytes_done = 0, bytes_total = 0;
  int64_t need_bytes = 0, free_bytes = -1;
  bool can_cancel = false;
  bool can_dismiss = false;  // the move is over and nothing of it is left to do here
  bool has_kit = false;      // the new Recovery Kit is at hand to be shown
};

enum class Button { kSaveKit, kCopyKit, kKitSaved, kAccountPage, kRetry, kCancel, kDismiss };
inline std::string_view ButtonText(Button button) {
  switch (button) {
    case Button::kSaveKit: return "Download Recovery Kit";
    case Button::kCopyKit: return "Copy Recovery Kit";
    case Button::kKitSaved: return "I’ve Saved It";
    case Button::kAccountPage: return "Open Account Page";
    case Button::kRetry: return "Try Again";
    case Button::kCancel: return "Cancel Move";
    case Button::kDismiss: return "Dismiss";
  }
  return "";
}

struct Card {
  std::string title;
  std::string status;         // what is happening, or how it ended
  std::string advice;         // what it waits for, or what to do now; may be empty
  bool progress = false;      // the bar, with `fraction` and `progress_text`
  double fraction = 0;
  std::string progress_text;
  bool kit = false;           // the new Recovery Kit is shown, with kKitText under it
  std::vector<Button> buttons;
};

inline constexpr std::string_view kKitText =
    "This is the only way to get your sync back if you lose every device. Copy it somewhere safe, such as a password manager. "
    "Anyone who has it can restore your sync, so keep it private.";

// Crescent Cloud said there is no room. The driver checks what became of the step, and closes an upload that was refused for this.
inline bool NoRoomThere(std::string_view problem) { return problem == "deviceLimit" || problem == "storageFull"; }
// Trying again can change something: the move waits for this, and is not being checked on or closed because of it.
inline bool TryAgainHelps(std::string_view state, std::string_view problem) {
  if (NoRoomThere(problem) && (state == "checking" || state == "cancelling")) return false;
  if (problem == "disk" && state == "cancelling") return false;  // (This Mac filled up while copying: the driver stops the move.)
  for (std::string_view helped : {"offline", "unconfirmed", "disk", "planEnded", "deviceLimit", "storageFull", "account", "store", "files", "membership", "otherMove",
                                  "unavailable", "timedOut", "pinMismatch", "conflict", "replica"}) {
    if (problem == helped) return true;
  }
  return false;
}

// The move stands still until this is put right, by the person or by something else that has to finish first: the card does not say that the library is being copied meanwhile. The other
// problems (nothing answers, an answer that proves nothing) come and go while the driver keeps asking.
inline bool StandsStill(std::string_view state, std::string_view problem) {
  if (state != "starting" && state != "preparing" && state != "copying") return false;
  return !problem.empty() && problem != "offline" && problem != "unconfirmed" && problem != "unavailable" && problem != "refused" && problem != "timedOut" && problem != "store";
}

// How much the move needs and how much there is, or "" when that was not measured.
inline std::string DiskText(const MoveFacts& facts) {
  if (facts.need_bytes <= 0) return "";
  std::string text(ByDirection(facts.direction, "Moving your library needs ", "Moving your library here needs ", "Moving your library needs "));
  text += SizeText(facts.need_bytes, true) + " of free space.";
  if (facts.free_bytes >= 0) text += " This " CRESCENT_COMPUTER " has " + SizeText(facts.free_bytes, false) + " free.";
  return text;
}

// What a move under way waits for, and the one thing the person can do about it. "" when nothing is wrong.
inline std::string WaitingText(const MoveFacts& facts) {
  const std::string_view p = facts.problem;
  const bool cancelling = facts.state == "cancelling";
  if (p.empty()) return "";
  if (p == "offline") return "This " CRESCENT_COMPUTER " can’t reach Crescent Cloud. Check your internet connection. The move goes on by itself once it’s back.";
  if (p == "unconfirmed") return "Crescent Cloud hasn’t confirmed the last step. Crescent Browser keeps asking, and you can try again now.";
  if (p == "disk") {
    const std::string sizes = DiskText(facts);
    if (cancelling) return "This " CRESCENT_COMPUTER " ran out of free space, so the move is being cancelled." + (sizes.empty() ? "" : " " + sizes);
    return (sizes.empty() ? std::string("This " CRESCENT_COMPUTER " doesn’t have enough free space.") : sizes) + " Free up some space, then try again.";
  }
  if (p == "planEnded") return "Your Crescent Cloud plan isn’t active, so the move is waiting. Check your account, then try again.";
  if (p == "deviceLimit") {
    if (cancelling) return "Crescent Cloud has no room for another device on your account, so the move is being cancelled.";
    if (facts.state == "checking") return "Crescent Cloud has no room for another device on your account.";
    return "Crescent Cloud has no room for another device on your account. Remove a device you no longer use, then try again.";
  }
  if (p == "storageFull") {
    if (cancelling) return "Your library is larger than your Crescent Cloud storage, so the move is being cancelled.";
    if (facts.state == "checking") return "Your library is larger than your Crescent Cloud storage.";
    return "Your library is larger than your Crescent Cloud storage. Check your account, then try again.";
  }
  if (p == "account") return "The move is waiting for the account that started it. Sign back in to that account to go on.";
  if (p == "realm") return "Another kind of Crescent Browser started this move. Open that one to go on with it.";
  if (p == "updateRequired") return "A newer version of Crescent Browser started this move. Update Crescent Browser to go on with it.";
  if (p == "store") return "Crescent Browser couldn’t read or save its data on this " CRESCENT_COMPUTER ". Try again. If it keeps happening, restart this " CRESCENT_COMPUTER ".";
  if (p == "files")
    return facts.can_cancel ? "One of your saved files is damaged and can’t be copied. Cancel the move to keep your library where it is."
                            : "One of your saved files is damaged and can’t be copied. Quit and reopen Crescent Browser, then try again.";
  if (p == "membership") return "This " CRESCENT_COMPUTER " is still finishing a change to your devices. The move goes on once that is done.";
  if (p == "otherMove") return "Another move of your library is under way. This one waits until that has finished.";
  if (p == "notMember") return "This " CRESCENT_COMPUTER " is no longer one of your library’s devices, so the move can’t go on.";
  if (p == "notFounder") return "Crescent Cloud can’t confirm that this library belongs to your account. Sign in to the account it was set up with.";
  if (p == "notTarget") return "Crescent Cloud no longer expects this " CRESCENT_COMPUTER " to take your library. Check your account.";
  if (p == "unavailable") return "Crescent Cloud can’t take this step just now. Crescent Browser keeps asking, and you can try again now.";
  if (p == "removing")
    return "Crescent Cloud is still removing the copy of your library it had before. That can take about half an hour, then the move goes on by itself.";
  if (p == "refused") return "Crescent Cloud closed this move, so it is being put away.";
  if (p == "timedOut") return "The last step took too long. Crescent Browser is waiting for Crescent Cloud to close it.";
  if (p == "pinMismatch") return "This " CRESCENT_COMPUTER " couldn’t confirm that it is talking to Crescent Cloud. Update Crescent Browser, then try again.";
  if (p == "conflict") return "Crescent Cloud’s records of this move don’t agree. It can’t go on until Crescent Cloud puts that right.";
  if (p == "replica") return "This " CRESCENT_COMPUTER "’s copy of your library can’t be used just now. Quit and reopen Crescent Browser, then try again.";
  // (A code this version does not know.)
  return "Something is holding up the move. Updating Crescent Browser may help.";
}

// Why a move that did not happen ended, and what to do. "" for one the person cancelled.
inline std::string EndedText(const MoveFacts& facts) {
  const std::string_view p = facts.problem;
  if (p.empty()) return "";
  if (p == "disk") return "This " CRESCENT_COMPUTER " didn’t have enough free space. Free up some space, then start the move again.";
  if (p == "deviceLimit") return "Crescent Cloud has no room for another device on your account. Remove a device you no longer use, then start the move again.";
  if (p == "storageFull") return "Your library is larger than your Crescent Cloud storage. Make it smaller or check your account, then start the move again.";
  if (p == "planEnded") return "Your Crescent Cloud plan isn’t active. Check your account, then start the move again.";
  if (p == "unconfirmed") return "Crescent Cloud didn’t accept the move. Start it again later.";
  if (p == "refused") return "Crescent Cloud closed the move. You can start it again.";
  if (p == "unavailable") return "Crescent Cloud couldn’t take the move just now. Start it again later.";
  if (p == "timedOut") return "The last step took too long. Start the move again when this " CRESCENT_COMPUTER " has a steady internet connection.";
  if (p == "otherMove") return "Another move of your library was under way. Once that has finished, start this one again if you still want it.";
  if (p == "notMember") return "Crescent Cloud couldn’t confirm that this " CRESCENT_COMPUTER " is one of your library’s devices. Check your devices, then start the move again.";
  if (p == "notFounder") return "Crescent Cloud couldn’t confirm that this library belongs to your account. Sign in to the account it was set up with, then start the move again.";
  if (p == "notTarget") return "Crescent Cloud no longer expects this " CRESCENT_COMPUTER " to take your library. You can start the move again.";
  // The others only make a move wait; should one be kept with its end, it still says what stood in the way.
  if (p == "offline") return "This " CRESCENT_COMPUTER " couldn’t reach Crescent Cloud. Check your internet connection, then start the move again.";
  if (p == "account") return "The account that started the move was signed out. Sign in to it, then start the move again.";
  if (p == "realm") return "Another kind of Crescent Browser started this move.";
  if (p == "updateRequired") return "Update Crescent Browser, then start the move again.";
  if (p == "store") return "Crescent Browser couldn’t read or save its data on this " CRESCENT_COMPUTER ". Restart this " CRESCENT_COMPUTER ", then start the move again.";
  if (p == "files") return "One of your saved files is damaged and couldn’t be copied.";
  if (p == "membership") return "A change to your devices wasn’t finished. Once it is, start the move again.";
  if (p == "pinMismatch") return "This " CRESCENT_COMPUTER " couldn’t confirm that it was talking to Crescent Cloud. Update Crescent Browser, then start the move again.";
  if (p == "conflict") return "Crescent Cloud’s records of the move didn’t agree. Start it again later.";
  if (p == "removing") return "Crescent Cloud was still removing the copy of your library it had before. Start the move again later.";
  if (p == "replica") return "This " CRESCENT_COMPUTER "’s copy of your library couldn’t be used. Quit and reopen Crescent Browser, then start the move again.";
  return "This version of Crescent Browser doesn’t know why the move ended. Update it, then start the move again.";
}

// The card of the move, or none when no move is kept.
inline std::optional<Card> CardFor(const MoveFacts& facts) {
  if (facts.state.empty() || facts.state == "idle") return std::nullopt;
  Card card;
  const std::string_view d = facts.direction;
  if (Over(facts.state)) {
    if (facts.state == "done") {
      card.title = ByDirection(d, "Moved to Crescent Cloud", "Moved to this " CRESCENT_COMPUTER, "Your library has moved");
      card.status = ByDirection(d, "Your library is on Crescent Cloud now.", "Your library is on this " CRESCENT_COMPUTER " now, and this " CRESCENT_COMPUTER " is your Hub.", "The move of your library is done.");
      card.advice = ByDirection(d, "This " CRESCENT_COMPUTER " keeps its own copy, and your other devices follow by themselves.",
                                "Keep this " CRESCENT_COMPUTER " on and reachable so that your other devices can sync.", "Your devices follow by themselves.");
    } else {
      card.title = facts.state == "failed" ? "The move didn’t happen" : facts.problem.empty() ? "Move cancelled" : "The move was stopped";
      card.status = ByDirection(d, "Your library stays on this " CRESCENT_COMPUTER ".", "Your library stays on Crescent Cloud.", "Your library stays where it was.");
      card.advice = EndedText(facts);
      if (facts.problem == "planEnded" || facts.problem == "storageFull") card.buttons.push_back(Button::kAccountPage);
    }
    if (facts.can_dismiss) card.buttons.push_back(Button::kDismiss);
    return card;
  }
  card.title = ByDirection(d, "Moving to Crescent Cloud", "Moving to this " CRESCENT_COMPUTER, "Moving your library");
  if (facts.state == "starting") {
    card.status = ByDirection(d, "Starting the move to Crescent Cloud…", "Starting the move to this " CRESCENT_COMPUTER "…", "Starting the move…");
  } else if (facts.state == "preparing") {
    card.status = ByDirection(d, "Getting your library ready…", "Getting this " CRESCENT_COMPUTER " ready…", "Getting ready…");
  } else if (facts.state == "copying") {
    card.status = ByDirection(d, "Copying your library to Crescent Cloud…", "Copying your library to this " CRESCENT_COMPUTER "…", "Copying your library…");
    if (facts.files_total > 0 || facts.bytes_total > 0) {
      card.progress = true;
      card.fraction = ProgressFraction(facts.files_done, facts.files_total, facts.bytes_done, facts.bytes_total);
      card.progress_text = ProgressText(facts.files_done, facts.files_total, facts.bytes_done, facts.bytes_total);
    }
  } else if (facts.state == "kit") {
    card.kit = facts.has_kit;
    card.status = facts.has_kit ? "Save your new Recovery Kit to go on with the move." : "Getting your new Recovery Kit ready…";
  } else if (facts.state == "switching") {
    card.status = ByDirection(d, "Switching your library to Crescent Cloud…", "Switching your library to this " CRESCENT_COMPUTER "…", "Switching your library over…");
  } else if (facts.state == "checking") {
    card.status = "Checking where the move stands…";
  } else if (facts.state == "cancelling") {
    card.status = "Cancelling the move…";
  } else {  // "finishing": the outcome is known, whichever it is
    card.status = "Finishing up the move…";
  }
  if (StandsStill(facts.state, facts.problem)) card.status = "The move is waiting.";
  card.advice = WaitingText(facts);
  if (card.advice.empty()) {
    if (facts.state == "preparing" || facts.state == "copying") card.advice = "You can keep using Crescent Browser while this happens.";
    else if (facts.state == "checking") card.advice = "Nothing changes until Crescent Cloud confirms it.";
  }
  if (card.kit) card.buttons = {Button::kSaveKit, Button::kCopyKit, Button::kKitSaved};
  if (facts.problem == "planEnded" || facts.problem == "notTarget" || (facts.problem == "storageFull" && TryAgainHelps(facts.state, facts.problem)))
    card.buttons.push_back(Button::kAccountPage);
  if (TryAgainHelps(facts.state, facts.problem)) card.buttons.push_back(Button::kRetry);
  if (facts.can_cancel) card.buttons.push_back(Button::kCancel);
  return card;
}

// While this is true the card stands in place of the account page's other sync cards: what they do would collide with the move. Once it is over and settled they are back under it.
inline bool CardStandsAlone(std::string_view state, bool can_dismiss) { return !state.empty() && state != "idle" && !(Over(state) && can_dismiss); }

// ---- The offer to start ----
// What the accounts service said of the account's Crescent Cloud access (CloudAccount::HostedEntitlement).
enum class CloudPlan { kUnknown, kActive, kPending, kNone, kCheckFailed };
inline CloudPlan CloudPlanFrom(std::string_view state, std::string_view error) {
  if (!error.empty()) return CloudPlan::kCheckFailed;
  return state == "active" ? CloudPlan::kActive : state == "pending" ? CloudPlan::kPending : CloudPlan::kNone;
}

struct OfferFacts {
  bool signed_in = false;
  bool several_accounts = false; // the Profiles of this browser are signed in to different accounts
  bool cloud_available = false;  // this build and account service offer Crescent Cloud
  bool hub_here = false;         // this Mac hosts the signed-in account's Hub
  bool cloud_computer = false;   // this Mac syncs the account's library through Crescent Cloud
  bool hub_running = false;
  bool kit_unsaved = false;      // the Hub's Recovery Kit has not been saved yet
  bool hub_move = false;         // the Hub is moving between two computers
  bool move_kept = false;        // a move to or from Crescent Cloud is under way
  CloudPlan plan = CloudPlan::kUnknown;
};
struct Offer {
  std::string direction;      // "upload" or "home"
  std::string text;           // what the move does, or what stands in its way
  bool move = false;          // the move can be started now
  bool account_page = false;
  bool check_again = false;   // ask the accounts service again
};
inline std::string_view MoveButtonText(std::string_view direction) { return direction == "upload" ? "Move to Crescent Cloud" : "Move to this " CRESCENT_COMPUTER; }

inline std::optional<Offer> OfferFor(const OfferFacts& facts) {
  if (!facts.signed_in || !facts.cloud_available || facts.move_kept || facts.hub_move) return std::nullopt;
  Offer offer;
  if (!facts.hub_here && !facts.cloud_computer) return std::nullopt;
  offer.direction = facts.hub_here ? "upload" : "home";
  if (facts.several_accounts) {
    offer.text = "To move your library, use the same account in every Profile that is signed in.";
    return offer;
  }
  if (facts.hub_here) {
    if (!facts.hub_running) {
      offer.text = "To move to Crescent Cloud, your Hub needs to be running on this " CRESCENT_COMPUTER ".";
    } else if (facts.kit_unsaved) {
      offer.text = "To move to Crescent Cloud, save your Recovery Kit first.";
    } else {
      switch (facts.plan) {
        case CloudPlan::kUnknown: return std::nullopt;
        case CloudPlan::kActive:
          offer.text = "With Crescent Cloud, your devices sync even while this " CRESCENT_COMPUTER " is off.";
          offer.move = true;
          break;
        case CloudPlan::kPending:
          offer.text = "Your Crescent Cloud plan is still being set up.";
          offer.check_again = true;
          offer.account_page = true;
          break;
        case CloudPlan::kNone:
          offer.text = "To move to Crescent Cloud, your account needs a Crescent Cloud plan.";
          offer.check_again = true;
          offer.account_page = true;
          break;
        case CloudPlan::kCheckFailed:
          offer.text = "Crescent Browser couldn’t check whether your account can use Crescent Cloud.";
          offer.check_again = true;
          break;
      }
    }
    return offer;
  }
  offer.text = "You can make this " CRESCENT_COMPUTER " your Hub and keep your library here instead of on Crescent Cloud.";
  offer.move = true;
  return offer;
}

struct Confirm {
  std::string title;
  std::vector<std::string> lines;
  std::string button, cancel;
};
inline Confirm ConfirmMove(std::string_view direction) {
  Confirm confirm;
  confirm.button = MoveButtonText(direction);
  confirm.cancel = "Cancel";
  if (direction == "upload") {
    confirm.title = "Move to Crescent Cloud?";
    confirm.lines = {"Your library and all your devices go on syncing, through Crescent Cloud.",
                     "This " CRESCENT_COMPUTER " keeps its own copy, and you can keep using Crescent Browser while it moves.",
                     "Your other devices follow by themselves. Your Recovery Kit stays the same."};
  } else {
    confirm.title = "Move to this " CRESCENT_COMPUTER "?";
    confirm.lines = {"This " CRESCENT_COMPUTER " becomes your Hub. It must be on and reachable for your other devices to sync.",
                     "Crescent Browser checks that there is enough free space before it copies your library.",
                     "Your library is removed from Crescent Cloud once it’s here. This doesn’t cancel your plan."};
  }
  return confirm;
}

// Signing out during a move: the person is told first.
inline Confirm ConfirmSignOut(std::string_view direction) {
  Confirm confirm;
  confirm.title = "Sign out during the move?";
  confirm.lines = {std::string(ByDirection(direction, "The move of your library to Crescent Cloud waits while you’re signed out.",
                                           "The move of your library to this " CRESCENT_COMPUTER " waits while you’re signed out.",
                                           "The move of your library waits while you’re signed out.")),
                   "Signing back in to the same account goes on with it."};
  confirm.button = "Sign Out";
  confirm.cancel = "Stay Signed In";
  return confirm;
}

// Why StartUpload or StartHome did not start (hosted_move_policy.h: RefusalName, or the driver's code).
inline std::string_view StartRefusedText(std::string_view code) {
  if (code.empty()) return "";
  if (code == "account") return "To move your library, sign in to the same account in every Profile that is signed in, then try again.";
  if (code == "hubMove") return "Your Hub is moving between computers. Start this move once that has finished.";
  if (code == "moveKept" || code == "MOVE_IN_PROGRESS") return "Another move of your library is under way. Start this one once that has finished.";
  if (code == "notHub") return "This " CRESCENT_COMPUTER " isn’t your Hub, so the move has to start on your Hub.";
  if (code == "hubNotRunning") return "Your Hub isn’t running on this " CRESCENT_COMPUTER ". Once it is, start the move again.";
  if (code == "notCloud") return "This " CRESCENT_COMPUTER " isn’t syncing through Crescent Cloud yet. Once it is, start the move again.";
  if (code == "NOT_READY") return "This " CRESCENT_COMPUTER " isn’t ready to move your library. Wait a moment, then try again.";
  if (code == "STORAGE") return "Crescent Browser couldn’t save the move on this " CRESCENT_COMPUTER ". Check that it has free space, then try again.";
  if (code == "DEVICE_REVOKED") return "This " CRESCENT_COMPUTER " is no longer one of your library’s devices, so it can’t move your library.";
  return "The move couldn’t start and nothing has changed. Quit and reopen Crescent Browser, then try again.";
}

// ---- The sidebar's sync status ----
// A move that waits for the person while Settings is closed. A move that waits for anything else goes on without them.
inline MoveNeed NeedFor(std::string_view state, std::string_view problem) {
  if (!UnderWay(state)) return MoveNeed::kNone;
  if (problem == "account") return MoveNeed::kSignIn;
  if (problem == "disk") return state == "cancelling" ? MoveNeed::kNone : MoveNeed::kDisk;
  return state == "kit" ? MoveNeed::kKit : MoveNeed::kNone;
}

// ---- The QA file (hosted_move.cc; never in a released build) ----
// "show <state> <upload|home|-> [problem]" draws the screens of a move that does not exist, "show off" goes back to the real one, and "offer <name>" draws the offer to start as it
// would look for the named facts, "offer off" as it is.
inline std::optional<MoveFacts> ParseQaShow(std::string_view line) {
  std::vector<std::string_view> words;
  while (!line.empty()) {
    const size_t end = line.find(' ');
    if (end != 0) words.push_back(line.substr(0, end));
    line = end == std::string_view::npos ? std::string_view() : line.substr(end + 1);
  }
  if (words.size() < 2 || words[0] != "show") return std::nullopt;
  MoveFacts facts;
  facts.state = words[1];
  if (facts.state == "off") {
    facts.state = "idle";
    return facts;
  }
  if (words.size() > 2 && words[2] != "-") facts.direction = words[2];
  if (words.size() > 3) facts.problem = words[3];
  facts.can_cancel = facts.state == "starting" || facts.state == "preparing" || facts.state == "copying" || facts.state == "kit";
  facts.can_dismiss = Over(facts.state);
  facts.has_kit = facts.state == "kit";
  facts.files_done = 12;
  facts.files_total = 40;
  facts.bytes_done = 1200000000;
  facts.bytes_total = 3400000000;
  if (facts.problem == "disk") {
    facts.need_bytes = 1900000000;
    facts.free_bytes = 1200000000;
  }
  return facts;
}
inline std::optional<OfferFacts> QaOfferFacts(std::string_view name) {
  OfferFacts facts;
  facts.signed_in = facts.cloud_available = facts.hub_here = facts.hub_running = true;
  facts.plan = CloudPlan::kActive;
  if (name == "upload") return facts;
  if (name == "home") {
    facts.hub_here = false;
    facts.cloud_computer = true;
  } else if (name == "accounts") {
    facts.several_accounts = true;
  } else if (name == "hubdown") {
    facts.hub_running = false;
  } else if (name == "kitunsaved") {
    facts.kit_unsaved = true;
  } else if (name == "pending") {
    facts.plan = CloudPlan::kPending;
  } else if (name == "noplan") {
    facts.plan = CloudPlan::kNone;
  } else if (name == "checkfailed") {
    facts.plan = CloudPlan::kCheckFailed;
  } else {
    return std::nullopt;
  }
  return facts;
}

}  // namespace crescent::hosted_move

#endif  // CRESCENT_HOSTED_MOVE_TEXT_H_
