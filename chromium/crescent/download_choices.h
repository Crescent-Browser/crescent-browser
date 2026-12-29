// Copyright 2026 Crescent Authors. MIT License.
// A download's warning and choices on its row in the recent downloads list,
// which replaces Chromium's download popup. Crescent offers exactly what
// Chromium's own popup would: which choices a download has, which sit on its
// row and which behind the warning the row opens, what is answered in
// Chromium's own dialog, and what is never opened. Every choice comes from
// Chromium's model (crescent/download_choices_chromium.h reads the popup's row
// and warning page); nothing here adds one, but for a file sent without HTTPS:
// "Always allow from this site" (OriginToAlwaysAllow), which saves the site
// setting Chromium's own check reads. These are the rules for showing them.
// Pure; tested by download_choices_smoke, against Chromium's model for every
// danger type, insecure status and scanning state.
#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "chrome/browser/download/download_commands.h"
#include "components/download/public/common/download_danger_type.h"
#include "components/download/public/common/download_item.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace crescent {

// One choice Chromium offers, in its words.
struct DownloadChoice {
  DownloadCommands::Command command;
  std::u16string label;
  bool prominent = false;  // Chromium's default button.
  bool warning = false;    // Chromium paints it in the warning colour.
  bool operator==(const DownloadChoice&) const = default;
};

// What Chromium's download popup says about one download now.
struct DownloadFacts {
  bool in_progress = false;
  bool dangerous = false;  // DownloadItem::IsDangerous: waits for a choice, or blocked.
  bool insecure = false;   // DownloadItem::IsInsecure.
  download::DownloadDangerType danger = download::DOWNLOAD_DANGER_TYPE_NOT_DANGEROUS;
  bool encrypted_archive = false;
  // Chromium's popup would show it now: the download interface is on, it
  // started within a day, and a warning nobody answered has not expired.
  bool offered = false;
  // Chromium has named the file and chosen where it goes (the target path is set), and the row has a name to show. Its popup lists nothing before
  // that ("Preparing download…" here, which a target with no displayed name shows too); until then the download can be cancelled and nothing else.
  bool target_known = true;
  // The popup's row.
  bool has_subpage = false;        // A click opens its warning.
  bool main_button_enabled = true;  // A click does something.
  std::optional<DownloadChoice> row_button;
  bool row_cancel = false;  // The row offers Cancel.
  // The warning page's buttons, in Chromium's order.
  std::vector<DownloadChoice> subpage;
  // Held only for its connection, from a site whose setting the person may
  // change (OriginToAlwaysAllow).
  bool can_always_allow = false;
  bool operator==(const DownloadFacts&) const = default;
};

// The site "Always allow from this site" is about, for a file held because it
// came without HTTPS; none where the choice is not offered. Chromium's check
// (chrome/browser/download/insecure_download_blocking.cc) reads the "Insecure
// content" setting of the page the download began on: `initiator`, or the tab's
// address where it has none. So the choice is offered only when
// - that page itself has no HTTPS: on a page with HTTPS the same setting would
//   also let the page run scripts sent without it; and
// - every address of the file is that same site, the one the person is asked
//   about, and not another it sent them on to.
inline std::optional<url::Origin> OriginToAlwaysAllow(const std::optional<url::Origin>& initiator,
                                                      const GURL& tab_url,
                                                      const std::vector<GURL>& file_urls) {
  const url::Origin site = initiator ? *initiator : url::Origin::Create(tab_url);
  if (site.opaque() || site.scheme() != url::kHttpScheme || file_urls.empty()) return std::nullopt;
  for (const GURL& url : file_urls)
    if (!site.IsSameOriginWith(url)) return std::nullopt;
  return site;
}

// Warnings whose answer needs Chromium's own dialog: the ones that take the
// file's password, and the scan with it that is under way (Chromium handles
// those buttons inside its popup, not through the download).
inline bool NeedsChromiumDialog(const DownloadFacts& facts) {
  if (!facts.in_progress || facts.insecure) return false;
  return facts.danger == download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_LOCAL_PASSWORD_SCANNING ||
         facts.danger == download::DOWNLOAD_DANGER_TYPE_ASYNC_LOCAL_PASSWORD_SCANNING ||
         (facts.danger == download::DOWNLOAD_DANGER_TYPE_PROMPT_FOR_SCANNING && facts.encrypted_archive);
}

// The choices that answer a warning.
inline bool AnswersWarning(DownloadCommands::Command command) {
  return command == DownloadCommands::KEEP || command == DownloadCommands::DISCARD ||
         command == DownloadCommands::REVIEW;
}

// What a click on a row does.
enum class DownloadRowClick {
  kOpen,         // Opens the file, or sets it to open when it arrives.
  kShowWarning,  // Opens and closes the row's warning.
  // Opens Chromium's Downloads page (chrome://downloads), which still offers a
  // choice the list no longer has.
  kShowDownloadsPage,
  kNothing,
};

struct DownloadRowPlan {
  // Never opened, revealed or set to open from the list or its menu: a file
  // waiting for a choice, blocked, being scanned or explained.
  bool held = false;
  // A download under way whose file Chromium has not named yet: nothing is opened, revealed or set to open
  // (DownloadItem::OpenDownload on an unfinished download toggles "open when complete", which it keeps and
  // acts on, for a file nobody has seen the type of).
  bool preparing = false;
  bool needs_choice = false;  // It waits for the person: the buttons' warning mark.
  DownloadRowClick click = DownloadRowClick::kNothing;
  std::optional<DownloadChoice> row_button;
  std::vector<DownloadChoice> warning;  // The buttons of the row's warning.
  bool always_allow = false;            // And "Always allow from this site" under them.
  bool chromium_dialog = false;         // The warning is answered in Chromium's dialog.
  bool cancel = false;                  // The row's ×.
  bool operator==(const DownloadRowPlan&) const = default;
};

inline DownloadRowPlan PlanDownloadRow(const DownloadFacts& facts) {
  DownloadRowPlan plan;
  plan.held = facts.dangerous || facts.insecure || facts.has_subpage || !facts.main_button_enabled ||
              (facts.row_button && AnswersWarning(facts.row_button->command));
  plan.cancel = facts.row_cancel;
  plan.preparing = facts.in_progress && !facts.target_known;
  if (!facts.offered) {
    // Chromium's popup no longer lists it, so the list offers no choice
    // either. A download still waiting for one has it on Chromium's Downloads
    // page, where its row leads: the Library, which draws these same rows,
    // can't offer it.
    const bool waits = facts.in_progress && (facts.dangerous || facts.insecure);
    plan.click = plan.preparing ? DownloadRowClick::kNothing
                 : !plan.held   ? DownloadRowClick::kOpen
                 : waits        ? DownloadRowClick::kShowDownloadsPage
                                : DownloadRowClick::kNothing;
    return plan;
  }
  plan.row_button = facts.row_button;
  if (facts.has_subpage) {
    plan.chromium_dialog = NeedsChromiumDialog(facts);
    if (!plan.chromium_dialog) plan.warning = facts.subpage;
    // It also keeps this file, so only where the warning offers that.
    plan.always_allow = facts.can_always_allow && facts.in_progress && facts.insecure && !facts.dangerous &&
                        std::ranges::any_of(plan.warning, [](const DownloadChoice& choice) {
                          return choice.command == DownloadCommands::KEEP;
                        });
    plan.click = DownloadRowClick::kShowWarning;
  } else {
    plan.click = plan.held || plan.preparing ? DownloadRowClick::kNothing : DownloadRowClick::kOpen;
  }
  plan.needs_choice = facts.in_progress && (facts.dangerous || facts.insecure) &&
                      (plan.row_button || !plan.warning.empty() || plan.chromium_dialog);
  return plan;
}

// Whether the row, as planned now, offers `command`: checked again as a button
// is pressed, so a download whose warning changed meanwhile gets nothing it no
// longer offers.
inline bool PlanOffers(const DownloadRowPlan& plan, DownloadCommands::Command command) {
  if (plan.row_button && plan.row_button->command == command) return true;
  return std::ranges::any_of(plan.warning, [command](const DownloadChoice& c) { return c.command == command; });
}

// Whether a button made for the warning `shown` may still be pressed: the
// download waits for the same thing. A warning can change under the pointer (an
// insecure file, kept, turns out to be risky as well); a button of the old one
// then does nothing, until the new one is on screen.
inline bool SameWarning(const DownloadFacts& shown, const DownloadFacts& now) {
  return shown.in_progress == now.in_progress && shown.dangerous == now.dangerous &&
         shown.insecure == now.insecure && shown.danger == now.danger;
}

// What a download's entry in a list shows, and what its buttons answer. While
// it stays the same the entry stays, keeping the keyboard focus and the warning
// open in it; any change makes it again, so a button on screen always answers
// what the download waits for now (SameWarning), even a change of danger that
// reads the same.
struct DownloadEntryState {
  download::DownloadItem::DownloadState state = download::DownloadItem::IN_PROGRESS;
  bool paused = false, safe_file = false, expanded = false, scanning = false;
  std::u16string name, status, summary, secondary, link;
  DownloadFacts facts;
  DownloadRowPlan plan;
  bool operator==(const DownloadEntryState&) const = default;
};

// Opening and revealing from a row, its menu or the keyboard. Checked as it
// happens: a file that became held since the row was drawn stays shut (opening
// an unfinished download sets it to open by itself once it arrives).
inline bool MayOpenFromList(const DownloadRowPlan& plan) {
  return !plan.held && !plan.preparing;
}

// What a click does: what the row showed when the person pressed it, and only
// while the download still asks for that. A download can change in the moment
// between its row being drawn and its click being read (a warning another window
// answered becomes a safe file): the click was meant for the warning, so it is
// dropped, never read again as "open".
inline DownloadRowClick ClickToRun(DownloadRowClick shown, DownloadRowClick now) {
  return shown == now ? now : DownloadRowClick::kNothing;
}

// The row's context menu.
struct DownloadMenu {
  bool open = false;
  bool reveal = false;
  bool pause_or_resume = false;
  bool cancel = false;
  bool discard = false;      // Chromium's "Delete from history" for a held file.
  bool delete_file = false;  // Only a finished, safe file.
  bool remove = false;       // From the download history.
};

inline DownloadMenu PlanDownloadMenu(const DownloadFacts& facts, const DownloadRowPlan& plan) {
  DownloadMenu menu;
  if (plan.held) {
    // A held file is never opened, revealed or kept from the menu.
    menu.discard = PlanOffers(plan, DownloadCommands::DISCARD);
    menu.cancel = facts.in_progress && !menu.discard;
  } else {
    menu.open = menu.reveal = !plan.preparing;
    menu.pause_or_resume = menu.cancel = facts.in_progress;
  }
  menu.delete_file = true;  // Enabled for a safe file only.
  menu.remove = !facts.in_progress;
  return menu;
}

// A download Chromium's popup would list in a window whose own list stands in
// for that popup.
struct PopupDownload {
  // The window's list can show it: a download of the window's own Profile.
  bool listable = false;
  // It has a warning, a choice or an explanation, or it is something no list of
  // Crescent's shows: someone has to be able to see it.
  bool must_be_seen = false;
  bool waits = false;  // It waits for a choice, which brings up the hidden sidebar's corner.
};

// Where that window can show it now.
struct DownloadListSurfaces {
  bool on_screen = false;  // The window is shown, not minimized.
  bool button = false;     // The footer's or the tab strip's Downloads button can be seen.
  bool list_open = false;  // The recent downloads list is open.
  bool library = false;    // The Library's Downloads page is on screen and lists it.
  bool corner = false;     // The sidebar is hidden and its corner can show.
};

// Whether Chromium's clock for a warning starts now: it waits for a choice (`held`), Chromium's popup would list it (`offered`), and some of its row is inside the list's viewport
// (`visible_height` > 0, from the row's visible bounds, which the list's scrolling clips): a row below the fold has not been shown, so its five minutes do not run while the person has
// not scrolled to it.
inline bool WarningClockStarts(bool held, bool offered, int visible_height) { return held && offered && visible_height > 0; }

// Whether a warning's row is in front of the person on this surface: the hover
// list that draws it is open, or the Library's Downloads page lists it and is on
// screen. A Downloads button alone shows that something waits, not what: it keeps
// the popup shut (ListStandsInForPopup) but starts no clock, which Chromium starts
// when the warning is on screen and which expires it five minutes later.
inline bool WarningRowShown(const DownloadListSurfaces& at) {
  return at.on_screen && (at.list_open || at.library);
}

// Whether Chromium's popup stays shut for this download: it has nothing that
// must be seen, or the window shows it. Where it doesn't (a private window and
// another Profile's warning, the Library on another page, a tab strip out of
// sight in full screen) Chromium's popup opens as it would, and the list records
// nothing as seen.
inline bool ListStandsInForPopup(const PopupDownload& download, const DownloadListSurfaces& at) {
  if (!download.must_be_seen) return true;
  return download.listable && at.on_screen &&
         (at.button || at.list_open || at.library || (at.corner && download.waits));
}

// What a floating window (picture in picture) holds back in a download's entry.
struct DownloadProtection {
  bool row = false;      // The row and its ×.
  bool choices = false;  // The row's button and the warning's.
  bool operator==(const DownloadProtection&) const = default;
};

// Chromium's popup is a window of its own, held back whole while such a window
// lies over any of it, and so is the recent downloads list, a bubble of its own
// (`own_window`). The Library is part of the browser window, which a floating
// window may lie anywhere over: there only the choices of an entry it lies over
// (`entry_covered`: its words and buttons together) are held back, and its rows
// stay.
inline DownloadProtection ProtectFromFloatingWindow(bool own_window, bool window_covered, bool entry_covered) {
  if (!window_covered) return {};
  if (own_window) return {.row = true, .choices = true};
  return {.choices = entry_covered};
}

// What a held row says when its choices are no longer in the list.
inline std::u16string HeldElsewhereStatus(const std::u16string& status) {
  const std::u16string hint = u"Choose in All Downloads";
  return status.empty() ? hint : status + u" · " + hint;
}

}  // namespace crescent
