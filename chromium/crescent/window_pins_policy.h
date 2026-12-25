// Copyright 2026 Crescent Authors. MIT License.
// Pins across windows (port plan later backlog: per-window pins; the Crest
// study's "Shared windows over one workspace", G2). Chromium windows own their
// tabs, so a pin lives in the window it was made in. Part 1: a window the
// person opens later starts with unloaded copies of the pins of the Profile's
// window with the most pins (crescent/window_pins.h). Part 2: a pin made,
// removed, renamed or moved in one window is made, removed, renamed or moved
// in the Profile's other windows, a pin open in another window shows its name
// alone, and the pins outlive the last window. Pure rules for what is copied and how
// windows are kept in step; tested in sidebar_policy_smoke
// (WINDOW_PINS_POLICY_PASS, WINDOW_PINS_SYNC_PASS).
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/removal_markers.h"

namespace crescent {

// A pinned tab being closed on purpose: the identity and the reason of the NEWEST attempt to close it. An attempt that was cancelled (the page asked whether to leave, and the answer was "stay") leaves nothing
// behind: a later attempt, by the person or by another computer's deletion, is the one that counts when the page goes.
struct PinClosingState {
  std::string identity;
  removals::Why why = removals::Why::kPersonDeleted;
  bool closing = false;
  void Begin(std::string pin, removals::Why reason) {
    identity = std::move(pin);
    why = reason;
    closing = true;
  }
  void Cancel() { closing = false; }
  // The page is gone: what the Profile forgets and why; nothing when the close was cancelled.
  std::optional<std::pair<std::string, removals::Why>> Gone() const {
    if (!closing) return std::nullopt;
    return std::make_pair(identity, why);
  }
};

// A pin to copy: its identity (shared by every window's copy, so exports
// list it once and later parts can keep copies in step), its Space and, when
// it is a pane of a split view, that split's id in the source window.
struct PinCopy {
  std::string identity, space, split;
};

// The words a pin's tab title takes before its name.
enum class PinTitleMark {
  kNone,
  kUnloaded,  // a single pin that is unloaded: no words in the title (as Arc shows none); the row's button and its accessible description say it
  kAway,      // "/", away from its saved page
};
// A pin whose page another window has open shows its name alone. Otherwise a
// single pin is unloaded (a split view's row says that with its button), and a
// loaded one is away from its saved page, which its title says with "/".
inline PinTitleMark PinTitleMarkFor(bool open_elsewhere, bool unloaded, bool split, bool away) {
  if (open_elsewhere) return PinTitleMark::kNone;
  if (unloaded && !split) return PinTitleMark::kUnloaded;
  return away ? PinTitleMark::kAway : PinTitleMark::kNone;
}

// Each identity once (the first), in order. Pins without an identity are
// all kept.
inline std::vector<PinCopy> UniquePins(const std::vector<PinCopy>& pins) {
  std::vector<PinCopy> unique;
  std::set<std::string> seen;
  for (const auto& pin : pins) {
    if (!pin.identity.empty() && !seen.insert(pin.identity).second) continue;
    unique.push_back(pin);
  }
  return unique;
}

// A kept pin's place, for what a deletion takes with it.
struct PinPlace {
  std::string identity, space, folder;  // folder "" for a pin at the top of its Space
  bool favorite = false;                // a Favorite belongs to the Profile, not to the Space it is shown with
};

// The pins that go with a deleted Space (`space`; "" for none) or with deleted folders (`folders`: a folder and its subfolders; empty for none): closed on purpose, so the
// Profile should stop keeping them, which a window merely lacking a pin is not. A Favorite is not in a Space (deleting the Space leaves it open), so a Space takes none.
inline std::set<std::string> PinsGoneWith(const std::vector<PinPlace>& pins, std::string_view space, const std::set<std::string>& folders) {
  std::set<std::string> gone;
  for (const auto& pin : pins) {
    if (pin.identity.empty()) continue;
    if ((!space.empty() && !pin.favorite && pin.space == space) || (!pin.folder.empty() && folders.contains(pin.folder))) gone.insert(pin.identity);
  }
  return gone;
}

// Of those, the pins no window holds now (`live`: the identities of every tab open in the Profile): a closed window's,
// which the Profile keeps for it. A deletion that only closes open tabs would forget them without a trace; they are
// what it has to give to the Archive besides. Each once, in the order kept.
inline std::vector<std::string> TablessPinsGoneWith(const std::vector<PinPlace>& pins, const std::set<std::string>& live,
                                                    std::string_view space, const std::set<std::string>& folders) {
  const std::set<std::string> gone = PinsGoneWith(pins, space, folders);
  std::vector<std::string> tabless;
  for (const auto& pin : pins) {
    if (gone.contains(pin.identity) && !live.contains(pin.identity) &&
        std::find(tabless.begin(), tabless.end(), pin.identity) == tabless.end())
      tabless.push_back(pin.identity);
  }
  return tabless;
}

// Runs [begin, end) of consecutive pins in one Space, in order: each is added
// in one go, and together they keep the source's order.
inline std::vector<std::pair<size_t, size_t>> SpaceRuns(const std::vector<PinCopy>& pins) {
  std::vector<std::pair<size_t, size_t>> runs;
  for (size_t i = 0; i < pins.size();) {
    size_t end = i + 1;
    while (end < pins.size() && pins[end].space == pins[i].space) ++end;
    runs.emplace_back(i, end);
    i = end;
  }
  return runs;
}

// The split views to rebuild: each split's pane identities in order, for
// splits with at least two copied panes that all have an identity.
inline std::vector<std::vector<std::string>> SplitPanes(const std::vector<PinCopy>& pins) {
  std::vector<std::string> order;
  std::map<std::string, std::vector<std::string>> panes;
  std::set<std::string> broken;
  for (const auto& pin : pins) {
    if (pin.split.empty()) continue;
    if (!panes.contains(pin.split)) order.push_back(pin.split);
    if (pin.identity.empty()) broken.insert(pin.split);
    panes[pin.split].push_back(pin.identity);
  }
  std::vector<std::vector<std::string>> splits;
  for (const auto& split : order) {
    if (!broken.contains(split) && panes[split].size() >= 2) splits.push_back(panes[split]);
  }
  return splits;
}

// The panes to join for a split view a fill noted when it was planned, in their order at the join. `now` is the pins the fill was read from,
// as they are then, and `held` the Space of each pin the filled window holds outside a split view. Empty unless those panes are still one
// split view, all in one Space, and the window holds each of them in that Space: joining panes of two Spaces moves one, which is reported as
// an edit and reaches the other windows.
inline std::vector<std::string> SplitStillJoined(const std::vector<std::string>& noted, const std::vector<PinCopy>& now,
                                                 const std::map<std::string, std::string>& held) {
  for (const std::vector<std::string>& panes : SplitPanes(now)) {
    if (!std::is_permutation(panes.begin(), panes.end(), noted.begin(), noted.end())) continue;
    std::set<std::string> spaces;
    for (const std::string& identity : panes) {
      const auto mine = held.find(identity);
      if (mine == held.end()) return {};
      spaces.insert(mine->second);
      for (const PinCopy& copy : now)
        if (copy.identity == identity) spaces.insert(copy.space);
    }
    return spaces.size() == 1u ? panes : std::vector<std::string>();
  }
  return {};
}

// ---------------------------------------------------------------- part 2 --

// What a pin is, as every window's copy of it should agree.
struct PinFacts {
  std::string identity, space, folder, name, emoji, saved_url;
  bool pinned = false, favorite = false;
  // Snoozed until, and joined its folder at (milliseconds since the Unix epoch, 0 none).
  int64_t snooze_until_ms = 0, added_ms = 0;

  // Everything the person can change on a pin, which is all but `pinned`.
  bool SameAs(const PinFacts& other) const {
    return identity == other.identity && space == other.space && folder == other.folder && name == other.name &&
           emoji == other.emoji && saved_url == other.saved_url && favorite == other.favorite &&
           snooze_until_ms == other.snooze_until_ms && added_ms == other.added_ms;
  }
};

// One copy of a pin that a window holds.
struct HeldPin {
  PinFacts facts;
  bool unloaded = false;  // a placeholder that hasn't loaded (or was unloaded again)
};

// What one other window holds of the pin that changed: its pinned copies of
// it, and whether it has any tab that isn't one of them (a window must not
// be closed out from under the person by tidying a copy away).
struct WindowHolds {
  std::vector<HeldPin> held;
  bool has_other_tabs = true;
  // The window holds the very tab that changed (`held` lists its other copies
  // of the pin, a tab dragged in beside its own placeholder, say): it is the
  // copy the others agree with, so it is never added or updated, and only
  // placeholders beside it go.
  bool holds_source = false;
};

// Why a pin was reported (crescent/window_pins.h NotifyPinChanged).
enum class PinChangeKind {
  kEdit,  // the person changed it: renamed, moved, another emoji, page or Favorite
  kPin,   // its pinned state changed: made, removed, or put into a window (a restored or dragged tab)
  kLoad,  // loaded or unloaded: what other windows' rows say, not what the pin is
  kPinnedHere,  // a tab already open in a window was made a pin there: the person's word, not a copy catching up
  kGone,  // the identity is no pin any more, though the tab that held it may stay under another (NotifyPinGone): nothing said of it later makes it one again
};

// How much a report decides. A pin made into one, removed, or edited is the
// person's word; a pin put into a window with a copy of it already open is that
// copy catching up (it has old data); a load changes no data at all.
inline int PinChangeRank(PinChangeKind kind, bool pinned) {
  if (kind == PinChangeKind::kEdit || kind == PinChangeKind::kPinnedHere || kind == PinChangeKind::kGone ||
      (kind == PinChangeKind::kPin && !pinned))
    return 3;
  return kind == PinChangeKind::kPin ? 2 : 1;
}
// Whether a reported pin takes the data of a pinned copy another window holds,
// instead of giving it its own: a tab that arrived as a pin (a restored window,
// a dragged tab) may carry old data. A tab the person pinned where it was does
// not: a stale copy (a reopened window's) must not undo what they named it.
inline bool PinCopyCatchesUp(PinChangeKind kind, bool pinned, bool pinned_elsewhere) {
  return kind == PinChangeKind::kPin && pinned && pinned_elsewhere;
}
// Whether a report waiting is replaced by a later one for the same pin: the
// later wins unless it decides less (an old copy turning up after an edit must
// not undo it). Nothing takes the place of a waiting "gone": no report decides
// more, and one that decides as much (an old copy renamed before it was let go)
// would bring the identity back.
inline bool PinReportReplaces(PinChangeKind waiting, bool waiting_pinned, PinChangeKind later,
                              bool later_pinned) {
  return waiting != PinChangeKind::kGone &&
         PinChangeRank(later, later_pinned) >= PinChangeRank(waiting, waiting_pinned);
}
// Puts `report` with the reports waiting for the pass, which hold one for each
// Profile and pin (`same_pin` finds it): it waits beside the others when none is
// of its pin, and else takes that one's place only by PinReportReplaces.
// `Note` has `kind` and `facts.pinned`.
template <typename Note, typename SamePin>
void QueuePinReport(std::vector<Note>& waiting, Note report, SamePin same_pin) {
  const auto same = std::find_if(waiting.begin(), waiting.end(), same_pin);
  if (same == waiting.end()) {
    waiting.push_back(std::move(report));
  } else if (PinReportReplaces(same->kind, same->facts.pinned, report.kind, report.facts.pinned)) {
    *same = std::move(report);
  }
}

enum class PinSyncAction {
  kAdd,     // the window has no copy: add an unloaded one
  kUpdate,  // its copy differs: make it the same
  kClose,   // an unloaded copy of a pin that is gone, or a second copy: close it
  kUnpin,   // a loaded copy of a pin that is gone: it stays open, as an ordinary tab
};

struct PinSyncStep {
  size_t window = 0;  // index into the windows given
  size_t held = 0;    // index into that window's `held` (unused for kAdd)
  PinSyncAction action = PinSyncAction::kAdd;
  bool operator==(const PinSyncStep&) const = default;
};

// What the other windows must do so they agree with `source`, the copy that
// changed (a window holding two copies keeps the one that has loaded, or the
// first). Windows already in step get nothing; so a window that has just been
// brought in step, told about again, stays put: this is what ends the
// chatter between windows.
inline std::vector<PinSyncStep> PlanPinSync(const PinFacts& source, const std::vector<WindowHolds>& windows) {
  std::vector<PinSyncStep> steps;
  if (source.identity.empty()) return steps;
  for (size_t w = 0; w < windows.size(); ++w) {
    const auto& held = windows[w].held;
    if (source.pinned) {
      if (windows[w].holds_source) {
        // The changed tab is here and stays: only a placeholder beside it is a second copy.
        for (size_t i = 0; i < held.size(); ++i)
          if (held[i].unloaded) steps.push_back({w, i, PinSyncAction::kClose});
        continue;
      }
      if (held.empty()) {
        steps.push_back({w, 0, PinSyncAction::kAdd});
        continue;
      }
      size_t keeper = 0;
      for (size_t i = 0; i < held.size(); ++i) {
        if (!held[i].unloaded) {
          keeper = i;
          break;
        }
      }
      if (!held[keeper].facts.SameAs(source)) steps.push_back({w, keeper, PinSyncAction::kUpdate});
      // Two copies in one window (a tab dragged in beside its own copy): the
      // placeholder goes; the one kept stays, so the window keeps a tab.
      for (size_t i = 0; i < held.size(); ++i) {
        if (i != keeper && held[i].unloaded) steps.push_back({w, i, PinSyncAction::kClose});
      }
    } else {
      size_t closing = 0;
      for (const auto& copy : held) closing += copy.unloaded ? 1 : 0;
      for (size_t i = 0; i < held.size(); ++i) {
        // Closing every copy must leave a tab, or the window would close.
        const bool leaves_a_tab = windows[w].has_other_tabs || closing < held.size();
        if (held[i].unloaded && leaves_a_tab) {
          steps.push_back({w, i, PinSyncAction::kClose});
        } else {
          steps.push_back({w, i, PinSyncAction::kUnpin});
        }
      }
    }
  }
  return steps;
}

// Another computer unpinned a pin this computer holds (apply.h: kUnpin; SPEC 6.10; owner rule 2026-12-09: "a pin unpinned on a phone becomes an open tab"; owner decision 2026-12-10, "Only where
// it's open": #334 rounds 11 to 15). The pin is kept as an ordinary Today tab only on a computer that HAS ITS PAGE: a copy that is loaded, or an ordinary tab already under the pin's identity.
// A computer that has only placeholders of the pin (never loaded, or unloaded) just loses the pin: its placeholders close and nothing opens, because the page is not here to keep.
//   Some copy is kept (loaded, or an ordinary page): the person's own Unpin is done on one window's copy (TabStripModel::SetTabPinned(.., false)) and window_pins' pass (PlanPinSync above) closes the
//   other windows' placeholders of it and leaves a loaded one open as an ordinary tab. This rule says which copy that is: a pinned one before a tab that is an ordinary page (a pin has to leave
//   Pinned first), a loaded page before a placeholder (the person's page; the placeholders in other windows then close: one Today tab, not one more per window), a window that shows the pin's Space
//   before another, the page in front before the others, then the window used most recently (the first). When a loaded page is already an ordinary tab under the pin's identity (the person
//   unpinned it here a moment ago, before the pass has run) and every pinned copy is a placeholder, that page is the one, so the person's one page is the one Today tab; the caller then reports it
//   (NotifyPinChanged) before it is given its identity, so the pass closes the placeholders by the old one.
//   Only placeholders: every one of them closes (kClosePlaceholders). A placeholder has never loaded, so no page is asked whether to leave. A placeholder that is its window's only tab leaves the window
//   with the Space's empty page, as after the person closes a window's last tab (the same as a pin removed by another computer): not a Today tab of the pin.
//   No copy at all: nothing to do (kNothing).
// Not covered, and left as it is: with a kept copy in one window, a window whose only tab is a placeholder is unpinned by the pass (PlanPinSync keeps the window open) and given an identity of its own,
// which is one more Today tab there; and with a loaded pinned copy and a loaded ordinary page at once, the pinned copy is the one unpinned and the page is given its identity by a later round (two
// Today tabs).
struct RemoteUnpinCopy {
  bool pinned = true;        // a pin (not a page the computer has open under the pin's identity)
  bool loaded = false;       // not a placeholder, or one already loading its page
  bool space_shown = false;  // the window's selected Space is the pin's
  bool active = false;       // the window's selected tab
};
struct RemoteUnpinPlan {
  enum class Kind { kNothing, kUnpinCopy, kClosePlaceholders };
  Kind kind = Kind::kNothing;
  size_t copy = 0;  // kUnpinCopy: index into the copies given
  bool operator==(const RemoteUnpinPlan&) const = default;
};
inline RemoteUnpinPlan PlanRemoteUnpin(const std::vector<RemoteUnpinCopy>& copies) {
  RemoteUnpinPlan plan;
  if (copies.empty()) return plan;
  // A copy this computer has the page of: a loaded one, or an ordinary tab (the person's own, under the pin's identity: it is never closed here, loaded or not).
  bool kept = false, loaded_pin = false, ordinary_page = false;
  for (const RemoteUnpinCopy& copy : copies) {
    if (copy.loaded || !copy.pinned) kept = true;
    if (copy.loaded && copy.pinned) loaded_pin = true;
    if (!copy.pinned) ordinary_page = true;
  }
  if (!kept) {
    plan.kind = RemoteUnpinPlan::Kind::kClosePlaceholders;
    return plan;
  }
  // The person's ordinary page, with nothing but placeholders pinned: it stays, and is the one.
  const bool keep_the_page = ordinary_page && !loaded_pin;
  auto rank = [&](size_t i) {
    if (keep_the_page) return (!copies[i].pinned ? 16 : 0) + (copies[i].space_shown ? 2 : 0) + (copies[i].active ? 1 : 0);
    return (copies[i].pinned ? 8 : 0) + (copies[i].loaded ? 4 : 0) + (copies[i].space_shown ? 2 : 0) + (copies[i].active ? 1 : 0);
  };
  size_t best = 0;
  for (size_t i = 1; i < copies.size(); ++i) {
    if (rank(i) > rank(best)) best = i;  // (the first of equal rank)
  }
  plan.kind = RemoteUnpinPlan::Kind::kUnpinCopy;
  plan.copy = best;
  return plan;
}

// What a Profile has said of the pins that fills still to run were planned for (a new window's second batch of more than 25 pins, added a frame later): a pin the Profile no longer has
// (removed, unpinned, deleted with its Space, taken by another computer) since then must not be brought back by a fill planned earlier, and a pin reported as one again (made, or changed) is the
// Profile's again (#334 rounds 11 and 12). Only the pins an outstanding fill names are in it, each with the count of fills that do: nothing is remembered for a pin no fill is waiting to add, and
// an entry goes with the last fill that named it. Plain structs and functions on std containers, so no class needs a constructor of its own.
struct FillPinRef {
  int fills = 0;         // fills still to run that name the pin
  bool dropped = false;  // the Profile has dropped it since
};
using FillLedger = std::map<std::string, FillPinRef>;
// A fill is planned for the pin. The mark is left as it is: a pin the Profile has dropped can still be held by a window's placeholder (an archived split's panes, until the queued unpin pass
// has run), and a window opened in that interval takes it as its template, so naming the pin proves nothing about the Profile. Only a report of the pin as a pin again clears it
// (LedgerKeepsPin), and without it the new fill and any older one between batches would add the pin back (#334 round 13).
inline void FillNamesPin(FillLedger& ledger, const std::string& identity) {
  ++ledger[identity].fills;
}
// A fill that named the pin is over (done, or cancelled: its window is closing or gone).
inline void FillReleasesPin(FillLedger& ledger, const std::string& identity) {
  const auto it = ledger.find(identity);
  if (it == ledger.end()) return;
  if (--it->second.fills <= 0) ledger.erase(it);
}
// The Profile dropped the pin: remembered only while a fill names it.
inline void LedgerDropsPin(FillLedger& ledger, const std::string& identity) {
  const auto it = ledger.find(identity);
  if (it != ledger.end()) it->second.dropped = true;
}
// The Profile has the pin (reported as one).
inline void LedgerKeepsPin(FillLedger& ledger, const std::string& identity) {
  const auto it = ledger.find(identity);
  if (it != ledger.end()) it->second.dropped = false;
}
inline bool LedgerHasDropped(const FillLedger& ledger, const std::string& identity) {
  const auto it = ledger.find(identity);
  return it != ledger.end() && it->second.dropped;
}
// Whether a queued fill adds the pin to the window: not when the window holds it already (added meanwhile by another pass, or put there by the person), and not when the Profile dropped it.
inline bool FillAddsPin(bool window_holds_it, bool profile_dropped_it) {
  return !window_holds_it && !profile_dropped_it;
}

// Whether a report still waiting for the pass is thrown away when another computer unpins the pin (#334 rounds 12 and 13): every earlier one for that pin that says it is a pin, whether its
// page has gone or is alive somewhere (an extension can move a pin's page into a popup, where it stays alive but is no longer in a window the unpin looks in; the pass would apply the
// report's pinned state to the normal windows and make the pin the Profile's again). Not the report of the unpin itself (it says "not a pin"), nor one of a load (it only refreshes rows).
// A pin made again afterwards is reported as usual, and is queued after this.
inline bool QueuedReportDiesWithRemoteUnpin(bool for_the_pin, bool says_pinned, bool only_rows) {
  return for_the_pin && says_pinned && !only_rows;
}

// How a window that has just been made comes by the Profile's pins (FillNewWindowPins). Four kinds of new window:
//  - one macOS brought back with its Today tabs because the person asked for a window when there was none (NoteReopenedWindows): it
//    carries a session restore's marks, and some menu commands leave no request; it is filled all the same, and takes a request that
//    was left, so no later window does. It holds the person's own pages, so it is never watched;
//  - one the person asked for (⌘N and the like: RequestWindowPins): it gets the pins when it has none of its own;
//  - one made by dragging a tab out of a window: it gets them too, without anyone asking, once the drag is over (a drag that ends in
//    another window's tab strip closes the new window, and it must not have been given pins meanwhile). The dragged tabs are its own,
//    pins among them: it is filled whatever it holds, and a pin it holds is never added a second time (FillAddsPin). It makes no request
//    of its own and takes none: the window that was asked for still has its turn;
//  - any other (session restore, extensions, Chromium's own, a private window): none.
struct NewWindowFacts {
  bool private_window = false;  // a private (off the record) window never gets copies
  bool spaces = true;           // the Profile's windows have Spaces (CanUseSpaces)
  bool restoring = false;       // made by a session restore (or carries the marks of one: see dragged_out)
  bool dragged_out = false;     // made by dragging a tab out of a window
  bool drag_active = false;     // a tab drag is still going on
  bool tabs_held = true;        // it holds a tab (the dragged ones), not an empty window about to close
  bool requested = false;       // the person asked for a window of the Profile a moment ago, and nothing has taken the request
  bool own_pins = false;        // it holds pins already (not counting a dragged window's)
  bool reopening = false;       // brought back by the restore that answers the person asking for a window (NoteReopenedWindows)
};
enum class NewWindowFill {
  kNone,
  kWaitForDrag,  // ask again a moment later
  kFill,
};
struct NewWindowFillPlan {
  NewWindowFill fill = NewWindowFill::kNone;
  bool takes_request = false;  // the fill answers a request (one fewer is waiting)
  bool watch_copies = false;   // the window is watched for being left as it was filled (HoldsOnlyPinCopies): never a window the person dragged a tab into
};
inline NewWindowFillPlan PlanNewWindowFill(const NewWindowFacts& facts) {
  if (facts.private_window || !facts.spaces) return {};
  // Pins it holds already (a restore of the whole session) are not added twice (FillAddsPin).
  if (facts.reopening) return {NewWindowFill::kFill, facts.requested, false};
  // A window made by a drag says it was a drag even when it carries a restore's marks: Chromium clones the source window's creation
  // parameters (a restored window's too) and then sets the drag's, so `restoring` is no sign that this one was restored.
  if (facts.dragged_out) {
    if (facts.drag_active) return {NewWindowFill::kWaitForDrag, false, false};
    if (!facts.tabs_held) return {};
    return {NewWindowFill::kFill, false, false};
  }
  if (facts.restoring || !facts.requested || facts.own_pins) return {};
  return {NewWindowFill::kFill, true, true};
}
// How often a window made by a drag asks whether the drag is over, and for how long (a drag is a person holding the button: minutes at the most).
inline constexpr int kDragFillPollMs = 200;
inline constexpr int kDragFillMaxPolls = 4500;  // fifteen minutes

// Where the pins a window lacks go among the pins it holds, so that it keeps the order of `template_order` (the Profile's pins, in the order its
// template window had them) whatever it holds already (a tab dragged into it, a pin it was given another way). `window_pins` are the identities
// of its pinned tabs in order; `to_add` are the pins to put in, in template order. The result has, for each of them, the index it is inserted at
// when they are inserted one after the other: right after the nearest pin before it in the template that the window holds then; else right before
// the nearest one after it; else at the end. A pin with no identity, or not in the template, goes at the end. A split view's panes are next to each
// other in the template, so they land next to each other (the second pane's nearest pin before it is the first).
inline std::vector<size_t> PinInsertionIndices(const std::vector<std::string>& template_order, std::vector<std::string> window_pins,
                                               const std::vector<std::string>& to_add) {
  std::vector<size_t> at;
  const auto position = [&](const std::string& identity) -> std::optional<size_t> {
    const auto found = std::find(window_pins.begin(), window_pins.end(), identity);
    if (found == window_pins.end()) return std::nullopt;
    return static_cast<size_t>(found - window_pins.begin());
  };
  for (const std::string& identity : to_add) {
    size_t index = window_pins.size();
    const auto place = identity.empty() ? template_order.end() : std::find(template_order.begin(), template_order.end(), identity);
    if (place != template_order.end()) {
      const size_t slot = static_cast<size_t>(place - template_order.begin());
      bool found = false;
      for (size_t before = slot; before > 0 && !found; --before) {
        if (const auto held = position(template_order[before - 1])) {
          index = *held + 1;
          found = true;
        }
      }
      for (size_t after = slot + 1; after < template_order.size() && !found; ++after) {
        if (const auto held = position(template_order[after])) {
          index = *held;
          found = true;
        }
      }
    }
    window_pins.insert(window_pins.begin() + static_cast<std::ptrdiff_t>(index), identity);
    at.push_back(index);
  }
  return at;
}

// The order of the Profile's pins from two sources: `primary` (the snapshot the Profile keeps, which a window that lost a pin does not shrink)
// with the pins only `extra` (the template window's) has put after the nearest pin before them in `extra` that `primary` has, else at the end.
// A pin torn out of [left, middle, right] leaves the template [left, right] and the snapshot [left, middle, right]: the order is the snapshot's.
inline std::vector<std::string> MergePinOrders(std::vector<std::string> primary, const std::vector<std::string>& extra) {
  for (size_t i = 0; i < extra.size(); ++i) {
    if (std::find(primary.begin(), primary.end(), extra[i]) != primary.end()) continue;
    size_t at = primary.size();
    for (size_t before = i; before > 0; --before) {
      const auto found = std::find(primary.begin(), primary.end(), extra[before - 1]);
      if (found != primary.end()) {
        at = static_cast<size_t>(found - primary.begin()) + 1;
        break;
      }
    }
    primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(at), extra[i]);
  }
  return primary;
}

// The order a window made by a drag is filled in: the source window's pins as they were at the moment of the detach (`captured`), whatever the
// Profile's snapshot says by then (ordinary sync may have appended the returning pin to the source and put a split view's panes back loose, and
// the snapshot is read from that window again) and whatever order the template window has (it has lost the pin); the snapshot only when nothing was
// captured; then the pins only the template has.
inline std::vector<std::string> PinOrderForFill(const std::vector<std::string>& captured, const std::vector<std::string>& snapshot,
                                                const std::vector<std::string>& template_order) {
  return MergePinOrders(captured.empty() ? snapshot : captured, template_order);
}

// One drag session of tabs out of a window (what a tear-off remembers): the source window's pin order as it was when the FIRST tab left it, and every
// pin that left it during the session. It is taken once: a later detach of the same drag (a multi-pin drag detaches its tabs one after another) adds
// to `moved` and leaves `order` as it was, and it is taken only for a tab drag (nothing is captured by closing a tab). A session belongs to one
// source window and, once claimed, to the one window the drag made (`destination`): no other window reads it, and it is let go when the drag is over.
struct DragSessionCapture {
  bool captured = false;
  std::vector<std::string> order;  // the source's pins, in order, before the first detach
  std::vector<std::string> moved;  // the pins that left, in the order `order` has them
  std::optional<int> destination;  // the window made by the drag (its id), once it has claimed the session
};
inline void CaptureDetach(DragSessionCapture& session, const std::vector<std::string>& current_order, const std::vector<std::string>& removed) {
  if (!session.captured) {
    session.captured = true;
    session.order = current_order;
  }
  for (const std::string& identity : session.order)
    if (std::find(removed.begin(), removed.end(), identity) != removed.end() &&
        std::find(session.moved.begin(), session.moved.end(), identity) == session.moved.end())
      session.moved.push_back(identity);
}
// The window `window` (an id) may use the session as its fill's order: the first window to ask is the one the drag made; no other after it.
inline bool ClaimDragSession(DragSessionCapture& session, int window) {
  if (!session.destination) session.destination = window;
  return *session.destination == window;
}
// The pins the Profile keeps at the moment a repair runs: what its snapshot has now (a pin unpinned anywhere is gone from it) and what any of its
// windows holds as a pin, minus what a fill's ledger says it dropped. Not what the session captured: a pin unpinned after the detach stays unpinned.
inline std::set<std::string> PinsKeptNow(const std::vector<std::string>& snapshot, const std::vector<std::string>& pinned_in_windows,
                                         const std::set<std::string>& dropped) {
  std::set<std::string> kept(snapshot.begin(), snapshot.end());
  kept.insert(pinned_in_windows.begin(), pinned_in_windows.end());
  for (const std::string& identity : dropped) kept.erase(identity);
  return kept;
}

// A pin tab was moved out of a window into another (dragged into a new window or into an existing one). The window it left keeps a copy, as
// every window of the Profile shows the Profile's pins: of the moved pins (`moved`, in the order they had in the window) the ones to put
// back there are those the window does not hold, the Profile still keeps (`kept`: its pins as the Profile has them) and has not dropped
// meanwhile. Part 2's pass does this too when no other window holds a copy; with another window holding one, a pin put into a window takes
// that copy's data and makes no copy for the others, so the window it left is brought back in step here.
inline std::vector<std::string> TearOffCopiesToRestore(const std::vector<std::string>& moved, const std::set<std::string>& held,
                                                       const std::set<std::string>& kept, const std::set<std::string>& dropped) {
  std::vector<std::string> restore;
  for (const std::string& identity : moved) {
    if (identity.empty() || held.contains(identity) || !kept.contains(identity) || dropped.contains(identity)) continue;
    if (std::find(restore.begin(), restore.end(), identity) == restore.end()) restore.push_back(identity);
  }
  return restore;
}

// The window whose pins a new window copies: the first (windows come most
// recently used first) with the most pins; -1 when none has any.
inline int TemplateWindow(const std::vector<int>& pin_counts) {
  int best = -1, most = 0;
  for (size_t i = 0; i < pin_counts.size(); ++i) {
    if (pin_counts[i] > most) {
      most = pin_counts[i];
      best = static_cast<int>(i);
    }
  }
  return best;
}

// Where the Today tabs of a window the person closes go (KeepTodayTabsOfClosingWindow). `windows` are the Profile's other windows, most
// recently used first: the first that is shown, else the first that a Profile switch hid; never one that is closing. -1 with none: the
// tabs stay in their window and come back with the next one.
struct TodayTargetFacts {
  bool closing = false;
  bool hidden = false;  // by a Profile switch (IsHiddenByHandOff)
};
inline int TodayTabsTarget(const std::vector<TodayTargetFacts>& windows) {
  int hidden = -1;
  for (size_t i = 0; i < windows.size(); ++i) {
    if (windows[i].closing) continue;
    if (!windows[i].hidden) return static_cast<int>(i);
    if (hidden < 0) hidden = static_cast<int>(i);
  }
  return hidden;
}

}  // namespace crescent
