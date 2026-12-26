// Copyright 2026 Crescent Authors. MIT License.
// What the screens say when a Crescent Cloud plan ends (plan_end.h): the panel that covers the browser, the list of computers to choose from, the card on Settings > Account, the question
// before the plan is cancelled and what the sidebar says. Every sentence and every choice of button is made here; plan_end_cover.cc and settings_view.cc only lay them out. What is acted on
// is the view's `block` and `action`; its `phase` is for the wording and for what Settings offers. No Chromium types, so that plan_end_text_smoke checks every case without a browser.
#ifndef CRESCENT_PLAN_END_TEXT_H_
#define CRESCENT_PLAN_END_TEXT_H_

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/computer_word.h"
#include "crescent/hosted_move_policy.h"
#include "crescent/hosted_move_text.h"
#include "crescent/plan_end_policy.h"
#include "crescent/sync_status_policy.h"

namespace crescent::plan_end {

// What a screen draws from. The dates are written by the caller, in the system's format and time zone; "" for one there is not.
struct Facts {
  View view;
  hosted_move::MoveFacts move;       // the move HostedMove keeps; state "idle" when there is none
  std::string ends_on, remove_on;    // view.ends_at and view.delete_at
  std::vector<std::string> used_on;  // view.choices' last_seen_at, in their order
};

// ---- Buttons ----
enum class Action {
  kChoose,       // opens the list of computers
  kClaim,        // Claim
  kSpaceRetry,   // SpaceCheck(false)
  kLater,        // SpaceCheck(true)
  kRead,         // reads the status again
  kMoveRetry,    // this and the five after it are the move's own (hosted_move_text.h)
  kSaveKit,
  kCopyKit,
  kKitSaved,
  kCancelMove,
  kAccountPage,
  kSignOut,
  kResume,       // ResumePlan
  kCancelPlan,   // CancelPlan, after ConfirmCancel
  kCancelAgain,  // CancelPlan that did not go through, asked again
};
struct Button {
  Action action = Action::kRead;
  std::string label;
  bool operator==(const Button&) const = default;
};

inline constexpr std::string_view kTryAgain = "Try Again";
inline constexpr std::string_view kChooseAnother = "Choose Another Computer";
inline constexpr std::string_view kChooseOne = "Choose a Computer";  // none is chosen yet
inline constexpr std::string_view kChooseRow = "Choose";            // beside a computer of the list
inline constexpr std::string_view kBack = "Back";

inline Button MakeButton(Action action, std::string_view label) { return Button{action, std::string(label)}; }

// ---- Names ----
// The chosen computer; a sentence that starts with it says `capital`.
inline std::string TargetName(const View& view, bool capital = false) {
  if (view.target && !view.target->name.empty()) return view.target->name;
  return capital ? "The computer you chose" : "the computer you chose";
}
inline std::string HubName(const View& view) {
  if (view.hub && !view.hub->name.empty()) return view.hub->name;
  if (view.moved_to && !view.moved_to->name.empty()) return view.moved_to->name;
  return "your Hub";
}
// The computer that is moving the library.
inline std::string MoverName(const View& view) {
  if (!view.moving_name.empty()) return view.moving_name;
  return view.target && !view.target->name.empty() ? view.target->name : "another computer";
}
// Another computer than this one was chosen to take the library.
inline bool ChosenElsewhere(const View& view) { return view.target && !view.target_here; }
// The service heard that the chosen computer has no room.
inline bool TargetShort(const View& view) { return view.target && !view.target->id.empty() && view.problem && view.problem->computer_id == view.target->id; }

// ---- What became of a choice ----
// The sentence for a code of CodeFor, Judge or RefusalName, or one of the engine's own; "" for none, and a general one for a code this version does not know.
inline std::string CodeText(std::string_view code, const View& view) {
  if (code.empty()) return "";
  if (code == "offline") return "This " CRESCENT_COMPUTER " can’t reach Crescent Cloud. Check your internet connection.";
  if (code == "changed")
    return view.target && !view.target->name.empty() ? view.target->name + " was chosen a moment ago." : "Your computers changed a moment ago. Choose again.";
  if (code == "nothingToMove") return "There’s nothing to move: your Crescent Cloud plan is running.";
  if (code == "notSyncing") return "The computer you chose isn’t syncing with Crescent Cloud, so it can’t take your library.";
  if (code == "invalidTarget") return "That computer can’t take your library. Choose another one.";
  if (code == "unknownComputer") return "Crescent Cloud doesn’t know this " CRESCENT_COMPUTER " yet. Wait a moment, then choose again.";
  if (code == "notTarget") return "Crescent Cloud no longer expects this " CRESCENT_COMPUTER " to take your library.";
  if (code == "laterUnavailable") return "Later isn’t possible any more.";
  if (code == "moveFirst") {
    const std::string hub = HubName(view);
    return "Your library is on " + (hub == "your Hub" ? std::string("another computer") : hub) + ". Cancel from that computer or the account page.";
  }
  if (code == "notResumable") return "Your library can’t move back to Crescent Cloud right now. Check your account page.";
  if (code == "noSubscription") return "There’s no Crescent Cloud subscription on this account. Check your account page.";
  if (code == "subscriptionEnded") return "Your Crescent Cloud subscription has ended. Check your account page.";
  if (code == "signInAgain") return "Sign out and sign in again, then choose again.";
  if (code == "unavailable") return "Crescent Cloud can’t do this just now.";
  if (code == "rateLimited") return "Too many tries. Wait a few minutes.";
  if (code == "billing") return "Crescent Cloud couldn’t change your subscription just now.";
  if (code == "failed") return "That didn’t work.";
  if (code == "movedNotCancelled") return "Your library is on this " CRESCENT_COMPUTER " now, but the subscription couldn’t be cancelled. Try again.";
  if (code == "busy") return "Crescent Browser is still working on your last choice.";
  if (code == "signedOut") return "You’re signed out, so nothing was changed.";
  if (code == "disk") return "This " CRESCENT_COMPUTER " doesn’t have enough free space for your library.";
  if (code == "moving") return "Your library is moving to this " CRESCENT_COMPUTER " first. Your subscription is cancelled after that.";
  if (code == "cancelled") return "The move to this " CRESCENT_COMPUTER " was cancelled.";
  if (code == "notMember") return "Crescent Cloud couldn’t confirm that this " CRESCENT_COMPUTER " is one of your library’s devices.";
  if (code == "notFounder") return "Crescent Cloud couldn’t confirm that this library belongs to your account.";
  if (code == "account") return "The move waits for one account: sign in to the same one in every Profile that is signed in.";
  if (code == "hubMove") return "Your Hub is moving between computers. The move waits until that has finished.";
  if (code == "moveKept") return "Another move of your library is under way. This one waits until that has finished.";
  if (code == "notHub") return "This " CRESCENT_COMPUTER " isn’t your Hub, so the move has to start on your Hub.";
  if (code == "hubNotRunning") return "Your Hub isn’t running on this " CRESCENT_COMPUTER ".";
  if (code == "notCloud") return "This " CRESCENT_COMPUTER " isn’t syncing through Crescent Cloud yet.";
  // The move's own reasons (hosted_move_text.h).
  const auto ended = [](std::string_view problem) {
    hosted_move::MoveFacts facts;
    facts.state = "failed";
    facts.problem = std::string(problem);
    return hosted_move::EndedText(facts);
  };
  const std::string text = ended(code);
  return text == ended("?") ? std::string("Something stopped this. Updating Crescent Browser may help.") : text;
}
// The account page is where a person looks into these.
inline bool AccountPageHelps(std::string_view code) {
  return code == "noSubscription" || code == "subscriptionEnded" || code == "moveFirst" || code == "notResumable";
}
// After another computer was chosen from the list.
inline std::string ChosenText(std::string_view name) {
  return "Your library will move to " + (name.empty() ? std::string("that computer") : std::string(name)) + " the next time Crescent Browser runs there.";
}

// ---- Room on this Mac ----
inline bool DiskStoppedMove(const Facts& facts) { return facts.move.direction == "home" && facts.move.problem == "disk"; }
// The last look at the disk found room enough.
inline bool RoomFound(const View& view) { return view.need_bytes > 0 && view.free_bytes >= view.need_bytes; }
// This Mac is the one to take the library and lacks the room: by its own look at the disk, by the move, or by what the service heard from it.
inline bool ShortHere(const Facts& facts) {
  const View& view = facts.view;
  if (ChosenElsewhere(view)) return false;  // the room here no longer matters
  if (DiskStoppedMove(facts) && (hosted_move::UnderWay(facts.move.state) || !RoomFound(view))) return true;
  if (!view.target_here && !view.moving_here && view.action != "move") return false;
  if (view.problem && !view.this_computer.empty() && view.problem->computer_id == view.this_computer) return true;
  return view.error == "disk" || Short(view.need_bytes, view.free_bytes);
}
// The newest figures that show the shortfall, or "" when there are none.
inline std::string ShortText(const Facts& facts) {
  const View& view = facts.view;
  hosted_move::MoveFacts sizes;
  sizes.direction = "home";
  if (view.need_bytes > 0 && Short(view.need_bytes, view.free_bytes)) {
    sizes.need_bytes = view.need_bytes;
    sizes.free_bytes = view.free_bytes;
  } else if (DiskStoppedMove(facts) && facts.move.need_bytes > 0) {
    sizes.need_bytes = facts.move.need_bytes;
    sizes.free_bytes = facts.move.free_bytes;
  } else if (view.problem && !view.this_computer.empty() && view.problem->computer_id == view.this_computer) {
    sizes.need_bytes = view.problem->need_bytes;
    sizes.free_bytes = view.problem->free_bytes;
  }
  return hosted_move::DiskText(sizes);
}

// ---- The panel that covers the browser ----
struct Panel {
  std::string title;
  std::vector<std::string> lines;
  std::string note;  // what became of the last choice
  bool progress = false;  // the bar, with `fraction` and `progress_text`
  double fraction = 0;
  std::string progress_text;
  bool kit = false;  // the new Recovery Kit is shown, with hosted_move::kKitText under it
  std::vector<Button> buttons;
  bool operator==(const Panel&) const = default;
};

inline constexpr std::string_view kReadyText = "Crescent Browser will be ready when the move is done.";
inline constexpr std::string_view kUnreachableText = "This " CRESCENT_COMPUTER " can’t reach Crescent Cloud. Check your internet connection.";

// The library is on its way to this Mac, or about to be.
inline Panel MovingPanel(const Facts& facts) {
  Panel panel;
  panel.title = "Moving your library to this " CRESCENT_COMPUTER;
  panel.lines = {std::string(kReadyText)};
  if (!hosted_move::UnderWay(facts.move.state)) {
    panel.lines.push_back("Getting this " CRESCENT_COMPUTER " ready…");
    return panel;
  }
  hosted_move::MoveFacts move = facts.move;
  if (move.direction.empty()) move.direction = "home";
  const std::optional<hosted_move::Card> card = hosted_move::CardFor(move);
  if (!card) return panel;
  const std::string waiting = hosted_move::WaitingText(move);
  if (move.state == "cancelling") panel.lines = {card->status};  // it will not be done
  if (!waiting.empty()) panel.lines.push_back(waiting);
  else if (move.state != "copying" && move.state != "cancelling") panel.lines.push_back(card->status);  // the bar says enough while it copies
  panel.progress = card->progress;
  panel.fraction = card->fraction;
  panel.progress_text = card->progress_text;
  panel.kit = card->kit;
  for (const hosted_move::Button button : card->buttons) {
    const std::string_view label = hosted_move::ButtonText(button);
    switch (button) {
      case hosted_move::Button::kSaveKit: panel.buttons.push_back(MakeButton(Action::kSaveKit, label)); break;
      case hosted_move::Button::kCopyKit: panel.buttons.push_back(MakeButton(Action::kCopyKit, label)); break;
      case hosted_move::Button::kKitSaved: panel.buttons.push_back(MakeButton(Action::kKitSaved, label)); break;
      case hosted_move::Button::kAccountPage: panel.buttons.push_back(MakeButton(Action::kAccountPage, label)); break;
      case hosted_move::Button::kRetry: panel.buttons.push_back(MakeButton(Action::kMoveRetry, label)); break;
      // Only where the sentence asks for it: the move is what gets the person their browser back.
      case hosted_move::Button::kCancel:
        if (move.problem == "files") panel.buttons.push_back(MakeButton(Action::kCancelMove, label));
        break;
      case hosted_move::Button::kDismiss: break;
    }
  }
  return panel;
}

// The cases of the panel, the first that holds; nullopt when the browser is not blocked.
inline std::optional<Panel> PanelFor(const Facts& facts) {
  const View& view = facts.view;
  if (!view.signed_in || !view.known || !view.block) return std::nullopt;
  const bool elsewhere = ChosenElsewhere(view);
  // (A move that is being closed because another computer was chosen is no longer what this Mac waits for.)
  const bool moving = hosted_move::UnderWay(facts.move.state) && facts.move.direction != "upload" && !(elsewhere && facts.move.state == "cancelling");
  Panel panel;
  if (moving && !DiskStoppedMove(facts)) {
    panel = MovingPanel(facts);
  } else if (view.sign_in_again) {
    panel.title = "Sign in again";
    panel.lines = {"Crescent Cloud needs you to sign in again on this " CRESCENT_COMPUTER ". Sign out, then sign in."};
    panel.buttons = {MakeButton(Action::kSignOut, "Sign Out")};
  } else if (ShortHere(facts)) {
    panel.title = "Not enough space on this " CRESCENT_COMPUTER;
    if (DiskStoppedMove(facts))
      panel.lines = {"This " CRESCENT_COMPUTER " ran out of free space while moving your library. Nothing has changed: your library is still on Crescent Cloud."};
    const std::string sizes = ShortText(facts);
    if (!sizes.empty()) panel.lines.push_back(sizes);
    else if (panel.lines.empty()) panel.lines = {CodeText("disk", view)};
    panel.buttons = {MakeButton(Action::kChoose, kChooseAnother), MakeButton(Action::kSpaceRetry, kTryAgain)};
    if (view.phase == "planned" && (view.target_here || view.moving_here)) panel.buttons.push_back(MakeButton(Action::kLater, "Later"));
  } else if (!view.held.empty() && view.action == "move" && !elsewhere) {
    panel.title = "The move to this " CRESCENT_COMPUTER " stopped";
    panel.lines = {CodeText(view.held, view)};
    panel.buttons = {MakeButton(Action::kSpaceRetry, kTryAgain), MakeButton(Action::kChoose, kChooseAnother)};
  } else if (view.moving && !view.moving_here) {
    panel.title = "Your library is moving";
    panel.lines = {view.moving->direction == "to-cloud" ? std::string("Your library is moving back to Crescent Cloud.")
                                                        : "Your library is moving to " + MoverName(view) + "."};
  } else if (!elsewhere && (view.moving_here || view.action == "move")) {
    panel = MovingPanel(facts);
  } else if (view.target_here) {
    panel.title = "Moving your library to this " CRESCENT_COMPUTER;
    panel.lines = {"This " CRESCENT_COMPUTER " can’t take your library yet."};
    panel.buttons = {MakeButton(Action::kChoose, kChooseAnother), MakeButton(Action::kSpaceRetry, kTryAgain)};
  } else if (elsewhere) {
    panel.title = "Your library is waiting";
    panel.lines = {"Waiting for " + TargetName(view) + " to take your library."};
    const bool gone = view.target->id.empty();
    if (gone) panel.lines.push_back(TargetName(view, true) + " isn’t signed in any more.");
    if (TargetShort(view)) panel.lines.push_back(TargetName(view, true) + " doesn’t have enough space for your library.");
    if (view.can_claim) panel.buttons.push_back(MakeButton(Action::kClaim, "Make This " CRESCENT_COMPUTER " My Hub Instead"));
    // Where waiting will not do: there is a way on even from a Mac that cannot take the library.
    if (gone || TargetShort(view)) panel.buttons.push_back(MakeButton(Action::kChoose, kChooseAnother));
  } else {
    const bool ended = view.phase != "planned";
    panel.title = ended ? "Your Crescent Cloud plan has ended" : "Your Crescent Cloud plan is ending";
    panel.lines = {"Your library is waiting on Crescent Cloud until " +
                   (facts.remove_on.empty() ? std::string(ended ? "about 90 days after the plan ended" : "about 90 days after the plan ends") : facts.remove_on) + "."};
    if (view.can_claim) panel.buttons = {MakeButton(Action::kClaim, "Make This " CRESCENT_COMPUTER " My Hub")};
    else panel.buttons = {MakeButton(Action::kChoose, kChooseOne)};
  }
  // (The case says some already; a cancellation that did not go through is Settings', which has the button to ask again.)
  if (view.error != "disk" && view.error != "movedNotCancelled" && !(view.error == "offline" && view.unreachable) && !(view.error == "signInAgain" && view.sign_in_again))
    panel.note = CodeText(view.error, view);
  if (view.unreachable) {
    // Only what was kept is shown, and nothing can be chosen until the service answers: what stays is what this Mac does by itself, and one way to ask again.
    const bool said = std::ranges::any_of(panel.lines, [](const std::string& line) { return line.starts_with("This " CRESCENT_COMPUTER " can’t reach Crescent Cloud."); });
    if (!said) panel.lines.push_back(std::string(kUnreachableText));
    std::erase_if(panel.buttons, [](const Button& button) {
      return button.action != Action::kSaveKit && button.action != Action::kCopyKit && button.action != Action::kKitSaved && button.action != Action::kCancelMove &&
             button.action != Action::kSignOut && button.action != Action::kSpaceRetry;  // (SpaceCheck reads again too, and tries a move that waits for room)
    });
    if (std::ranges::none_of(panel.buttons, [](const Button& button) { return button.action == Action::kSpaceRetry; }))
      panel.buttons.push_back(MakeButton(Action::kRead, kTryAgain));
  }
  return panel;
}

// ---- The list of computers ----
inline std::string_view KindText(std::string_view platform) {
  return platform == "macos" ? "Mac" : platform == "windows" ? "PC" : platform == "linux" ? "Linux computer" : "Computer";
}
struct ComputerRow {
  std::string id;      // for Retarget
  std::string name;
  std::string detail;  // the kind, and when it was last used
  bool operator==(const ComputerRow&) const = default;
};
struct ComputerList {
  std::string title = "Choose another computer";
  std::string empty;  // what there is to say when there is none
  std::vector<ComputerRow> rows;
  bool operator==(const ComputerList&) const = default;
};
// The computers that may be chosen, this one left out, the most recently seen first.
inline ComputerList ListFor(const Facts& facts) {
  const View& view = facts.view;
  std::vector<std::pair<int64_t, ComputerRow>> found;
  for (size_t i = 0; i < view.choices.size(); ++i) {
    const Computer& computer = view.choices[i];
    if (!view.this_computer.empty() && computer.id == view.this_computer) continue;
    ComputerRow row{computer.id, computer.name.empty() ? std::string(KindText(computer.platform)) : computer.name, std::string(KindText(computer.platform))};
    if (i < facts.used_on.size() && !facts.used_on[i].empty()) row.detail += " · last used " + facts.used_on[i];
    found.emplace_back(computer.last_seen_at, std::move(row));
  }
  std::ranges::stable_sort(found, [](const auto& a, const auto& b) { return a.first > b.first; });
  ComputerList list;
  for (auto& [seen, row] : found) list.rows.push_back(std::move(row));
  if (list.rows.empty()) {
    list.empty =
        "None of your other computers syncs with Crescent Cloud right now. Open Crescent Browser on another computer and sign in, then choose it here.";
  }
  return list;
}

// ---- Settings > Account ----
struct SettingsCard {
  std::vector<std::string> lines;
  std::string note;  // what became of the last choice
  std::vector<Button> buttons;
  bool operator==(const SettingsCard&) const = default;
};

// Cancelling from here is offered only where it is known that there is a plan that renews: the library is on Crescent Cloud and no end is set, or it is on its way back from this Hub.
inline bool MayCancel(const View& view) {
  if (!view.signed_in || !view.known || view.from_disk || view.sign_in_again || !view.wish.empty() || view.moving) return false;
  if (view.phase == "none") return view.hosted && (view.cloud_computer || view.hosts_hub);
  return view.phase == "returning" && view.hosts_hub;
}

// nullopt when the page has nothing to say of a plan, and while a move is kept: its card stands alone then.
inline std::optional<SettingsCard> SettingsFor(const Facts& facts) {
  const View& view = facts.view;
  if (!view.signed_in || !view.known || hosted_move::CardStandsAlone(facts.move.state, facts.move.can_dismiss)) return std::nullopt;
  SettingsCard card;
  const auto offer = [&card](Action action, std::string_view label) { card.buttons.push_back(MakeButton(action, label)); };
  if (view.phase == "deleted" || view.action == "start-hub") {
    card.lines = {std::string("Crescent Cloud deleted your library after your plan ended.") + (view.of_library ? " This " CRESCENT_COMPUTER " still has its own copy." : "")};
  } else if (!view.wish.empty()) {
    card.lines = {view.hosts_hub ? "Cancelling your subscription…" : "Your library is moving to this " CRESCENT_COMPUTER " first, then your subscription is cancelled."};
  } else if (view.phase == "planned" || view.phase == "ended") {
    const bool ended = view.phase == "ended";
    const std::string first = ended ? "Your Crescent Cloud plan has ended."
                              : facts.ends_on.empty() ? "Your Crescent Cloud plan is ending."
                                                      : "Your Crescent Cloud plan ends on " + facts.ends_on + ".";
    if (view.hosts_hub) {
      // The library is here already.
    } else if (view.sign_in_again && view.of_library) {
      card.lines = {"Sign out and sign in again, so that this " CRESCENT_COMPUTER " can keep up with your Crescent Cloud plan."};
    } else if (!view.held.empty() && view.action == "move" && !ChosenElsewhere(view) && view.of_library) {
      card.lines = {CodeText(view.held, view)};
      offer(Action::kSpaceRetry, kTryAgain);
      offer(Action::kChoose, kChooseAnother);
    } else if (TargetShort(view) && !view.moving) {
      card.lines = {(view.target_here ? std::string("This " CRESCENT_COMPUTER) : TargetName(view, true)) + " doesn’t have enough space for your library. " +
                    (ended ? first : facts.ends_on.empty() ? std::string("Your plan is ending.") : "Your plan ends on " + facts.ends_on + ".")};
      if (view.of_library) {
        offer(Action::kChoose, kChooseAnother);
        if (view.target_here) offer(Action::kSpaceRetry, kTryAgain);  // only the chosen computer can look at its own room again
      }
    } else if (view.moving && !view.moving_here) {
      card.lines = {first + " Your library is moving to " + MoverName(view) + "."};
    } else if (view.target && !view.target->id.empty()) {
      const std::string name = view.target_here ? std::string("this " CRESCENT_COMPUTER) : TargetName(view);
      card.lines = {first + (ended ? " Your library moves to " + name + " when Crescent Browser runs there." : " Your library moves to " + name + " then.")};
    } else if (ended) {
      card.lines = {first + " Your library is waiting on Crescent Cloud until " +
                    (facts.remove_on.empty() ? std::string("about 90 days after the plan ended") : facts.remove_on) + "."};
      if (view.of_library && view.can_claim) offer(Action::kClaim, "Make This " CRESCENT_COMPUTER " My Hub");
      else if (view.of_library) offer(Action::kChoose, kChooseOne);
    } else if (!view.of_library) {
      card.lines = {first};
    } else if (view.can_claim) {
      card.lines = {first + " Make this " CRESCENT_COMPUTER " your Hub before then."};
      offer(Action::kClaim, "Make This " CRESCENT_COMPUTER " My Hub");
    } else {
      card.lines = {first + " Choose a computer to be your Hub before then."};
      offer(Action::kChoose, kChooseOne);
    }
  } else if (view.phase == "moved") {
    if (view.hosts_hub) {
      card.lines = {"Your library is on this " CRESCENT_COMPUTER " now."};
      offer(Action::kResume, "Move Back to Crescent Cloud");
    } else if (view.of_library) {
      card.lines = {"Syncing through " + HubName(view) + "."};
      offer(Action::kResume, "Move Back to Crescent Cloud");
    } else {
      card.lines = {"Your library is on " + HubName(view) + " now."};
    }
  } else if (view.phase == "returning") {
    const bool retrying = !view.held.empty() || (facts.move.direction == "upload" && hosted_move::Over(facts.move.state) && facts.move.state != "done");
    if (view.hosts_hub && retrying) {
      card.lines = {"Crescent Cloud can’t take your library yet. This " CRESCENT_COMPUTER " keeps syncing your devices."};
      if (!view.held.empty()) offer(Action::kSpaceRetry, kTryAgain);  // (a move that failed by itself is tried again by itself)
    } else if (view.hosts_hub) {
      card.lines = {"Moving your library back to Crescent Cloud…"};
    } else if (view.of_library) {
      card.lines = {"Syncing through " + HubName(view) + " until your library is back on Crescent Cloud."};
    } else {
      card.lines = {"Your library is moving back to Crescent Cloud."};
    }
  }
  if (MayCancel(view)) {
    if (view.phase == "none" && view.error != "moveFirst") card.lines = {"Your library is on Crescent Cloud."};  // (that one says where it is)
    offer(Action::kCancelPlan, "Cancel Crescent Cloud…");
  }
  card.note = CodeText(view.error, view);
  if (view.error == "disk" && !ShortText(facts).empty()) card.note = ShortText(facts);
  if (AccountPageHelps(view.error)) offer(Action::kAccountPage, hosted_move::ButtonText(hosted_move::Button::kAccountPage));
  if (view.error == "movedNotCancelled") {
    std::erase_if(card.buttons, [](const Button& button) { return button.action == Action::kSpaceRetry; });  // one Try Again, and it is the one the sentence means
    offer(Action::kCancelAgain, kTryAgain);
  }
  if (view.unreachable && !card.buttons.empty()) {  // as on the panel: nothing can be chosen until the service answers
    card.lines.push_back(std::string(kUnreachableText));
    card.buttons = {MakeButton(Action::kRead, kTryAgain)};
    if (card.note == kUnreachableText) card.note.clear();
  }
  if (card.lines.empty() && card.note.empty() && card.buttons.empty()) return std::nullopt;
  return card;
}

// The question before the plan is cancelled.
inline hosted_move::Confirm ConfirmCancel(const Facts& facts) {
  hosted_move::Confirm confirm;
  confirm.title = "Cancel Crescent Cloud?";
  std::string text = facts.ends_on.empty() ? std::string() : "Your plan stays paid until " + facts.ends_on + ". ";
  text += facts.view.hosts_hub ? "Your library stays on this " CRESCENT_COMPUTER ", and your subscription is cancelled."
                               : "Your library moves to this " CRESCENT_COMPUTER " first, then your subscription is cancelled. This " CRESCENT_COMPUTER " becomes your Hub.";
  confirm.lines = {text};
  confirm.button = "Cancel Crescent Cloud";
  confirm.cancel = "Keep Crescent Cloud";
  return confirm;
}

// ---- The sidebar's sync status ----
// What waits for the person while the browser can still be used.
inline PlanNeed NeedFor(const View& view) {
  if (!view.signed_in || !view.known || !view.of_library || view.block || view.hosts_hub) return PlanNeed::kNone;
  if (view.phase != "planned" && view.phase != "ended") return PlanNeed::kNone;
  if (view.sign_in_again) return PlanNeed::kSignIn;
  if (view.phase != "planned" || view.action == "start-hub") return PlanNeed::kNone;
  if (TargetShort(view)) return PlanNeed::kSpace;
  if ((!view.target || view.target->id.empty()) && !view.moving) return PlanNeed::kChoose;
  return PlanNeed::kNone;
}

// ---- The QA file (plan_end.cc; never in a released build) ----
// "show <name>" draws the screens of a case that does not exist, with made-up computers and dates, and "show off" goes back to the real one.
struct Shown {
  Facts facts;
  bool list = false;  // the panel opens on its list of computers
};
inline constexpr std::string_view kQaKit = "XXXXX-XXXXX-XXXXX-XXXXX";  // stands where a Recovery Kit is shown
inline constexpr std::string_view kQaShowNames[] = {
    "moving",        "moving-starting", "moving-waiting",  "moving-kit",   "space",          "space-ended",   "space-copy",    "moving-other",
    "waiting",       "waiting-space",   "nobody",          "nobody-no-date", "choose",       "choose-none",   "held",          "sign-in",
    "offline",       "deleted",         "planned-target",  "planned-here", "planned-none",   "planned-space", "moved-hub",     "moved",
    "returning-hub", "returning-retry", "returning",       "cancel",       "cancel-failed",  "move-first",    "resume-ended"};
inline std::optional<Shown> QaShown(std::string_view name) {
  if (std::ranges::find(kQaShowNames, name) == std::ranges::end(kQaShowNames)) return std::nullopt;
  Shown shown;
  Facts& f = shown.facts;
  View& v = f.view;
  // The base: a plan that has ended, a computer that synced the library, nothing chosen.
  v.signed_in = v.known = v.of_library = v.cloud_computer = true;
  v.phase = "ended";
  v.this_computer = "this";
  v.action = "none";
  v.block = true;
  v.can_claim = true;
  v.choices = {Computer{"this", "This Mac", "macos", 0, true, true}, Computer{"mini", "Mac mini", "macos", 2, true, true}, Computer{"air", "MacBook Air", "macos", 1, true, true}};
  f.used_on = {"", "18 December 2026", "2 December 2026"};
  f.ends_on = "14 January 2027";
  f.remove_on = "14 April 2027";
  const auto chosen = [&v](std::string_view id, std::string_view computer) {
    v.target = Target{std::string(id), std::string(computer), "macos", "", 1, true};
    v.target_here = id == "this";
  };
  const auto mine = [&] {
    chosen("this", "This Mac");
    v.action = "move";
    v.can_claim = false;
  };
  const auto moving = [&](std::string_view state, std::string_view problem) {
    mine();
    f.move.state = std::string(state);
    f.move.direction = "home";
    f.move.problem = std::string(problem);
    f.move.can_cancel = true;
    f.move.files_done = 12;
    f.move.files_total = 40;
    f.move.bytes_done = 1200000000;
    f.move.bytes_total = 3400000000;
    f.move.has_kit = state == "kit";
  };
  const auto short_of = [&] {
    mine();
    v.need_bytes = 1900000000;
    v.free_bytes = 1200000000;
  };
  const auto usable = [&](std::string_view phase) {  // a Settings case: the browser is not blocked
    v.phase = std::string(phase);
    v.block = false;
    v.hosted = phase == "none" || phase == "planned" || phase == "ended";
  };
  if (name == "moving") {
    moving("copying", "");
  } else if (name == "moving-starting") {
    mine();
  } else if (name == "moving-waiting") {
    moving("copying", "offline");
  } else if (name == "moving-kit") {
    moving("kit", "");
  } else if (name == "space") {
    short_of();
    v.phase = "planned";
  } else if (name == "space-ended") {
    short_of();
  } else if (name == "space-copy") {
    moving("copying", "disk");
    f.move.need_bytes = 1900000000;
    f.move.free_bytes = 1200000000;
  } else if (name == "moving-other") {
    chosen("mini", "Mac mini");
    v.moving = Moving{"mini", "to-personal", true, false, false, ""};
    v.moving_name = "Mac mini";
  } else if (name == "waiting" || name == "waiting-space") {
    chosen("mini", "Mac mini");
    if (name == "waiting-space") v.problem = Problem{"disk", "mini", "Mac mini", "macos", 1900000000, 1200000000, 1, false};
  } else if (name == "nobody") {
  } else if (name == "nobody-no-date") {
    f.remove_on.clear();
  } else if (name == "choose" || name == "choose-none") {
    chosen("mini", "Mac mini");
    v.problem = Problem{"disk", "mini", "Mac mini", "macos", 1900000000, 1200000000, 1, false};
    shown.list = true;
    if (name == "choose-none") {
      v.choices.resize(1);
      f.used_on.resize(1);
    }
  } else if (name == "held") {
    mine();
    v.held = "cancelled";
  } else if (name == "sign-in") {
    v.sign_in_again = true;
  } else if (name == "offline") {
    v.from_disk = v.unreachable = true;
  } else if (name == "deleted") {
    usable("deleted");
    v.action = "start-hub";
  } else if (name == "planned-target") {
    usable("planned");
    chosen("mini", "Mac mini");
  } else if (name == "planned-here") {
    usable("planned");
    chosen("this", "This Mac");
  } else if (name == "planned-none") {
    usable("planned");
  } else if (name == "planned-space") {
    usable("planned");
    chosen("this", "This Mac");
    v.problem = Problem{"disk", "this", "This Mac", "macos", 1900000000, 1200000000, 1, true};
  } else if (name == "moved-hub" || name == "moved") {
    usable("moved");
    v.hosts_hub = name == "moved-hub";
    v.hub = HubComputer{v.hosts_hub ? "this" : "mini", v.hosts_hub ? "This Mac" : "Mac mini"};
  } else if (name == "returning-hub" || name == "returning-retry" || name == "returning") {
    usable("returning");
    v.hosts_hub = name != "returning";
    v.hub = HubComputer{v.hosts_hub ? "this" : "mini", v.hosts_hub ? "This Mac" : "Mac mini"};
    if (name == "returning-retry") v.held = "unavailable";
  } else if (name == "cancel") {
    usable("none");
  } else if (name == "cancel-failed") {
    usable("none");
    v.hosted = false;
    v.hosts_hub = true;
    v.error = "movedNotCancelled";
  } else if (name == "move-first") {
    usable("none");
    v.hub = HubComputer{"mini", "Mac mini"};
    v.error = "moveFirst";
  } else if (name == "resume-ended") {
    usable("moved");
    v.hub = HubComputer{"mini", "Mac mini"};
    v.error = "subscriptionEnded";
  }
  return shown;
}

}  // namespace crescent::plan_end

#endif  // CRESCENT_PLAN_END_TEXT_H_
