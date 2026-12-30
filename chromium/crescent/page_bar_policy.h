// Copyright 2026 Crescent Authors. MIT License.
// Page bars: a bar above every page and split pane of a normal window, with
// that page's back, forward and reload, its address and its own buttons.
// Pure rules, tested by page_bar_policy_smoke: when a window has bars, what
// a bar shows as the page narrows, how the address is written and shortened,
// when a bar says its page is recording or shared, the split button's menu,
// where a split's bars start, the room the window buttons take, and when
// those buttons show while the sidebar is hidden. The views are
// crescent/page_bar.cc (the bar) and crescent/page_bar_window.cc (its place
// in the window).
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/i18n/case_conversion.h"
#include "components/browser_apis/ui_controllers/toolbar/toolbar_ui_api_data_model.mojom-shared.h"
#include "components/tabs/public/tab_alert.h"
#include "components/url_formatter/url_formatter.h"
#include "crescent/start_page.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace crescent {

inline constexpr int kPageBarHeight = 36;
inline constexpr int kPageBarButton = 28;   // A square button.
inline constexpr int kPageBarGap = 2;       // Between buttons.
inline constexpr int kPageBarPadding = 4;   // At the bar's two ends.
// A split pane with a bar is never narrower than this while the row has room
// (the pane under the window buttons gets a little more, and at least
// PageBarFirstPaneNeed).
inline constexpr int kPageBarPaneFloor = 120;
inline constexpr int kPageBarFirstPaneFloor = 140;
// The border a split pane draws around its bar and page: Chromium's padding and
// outline (checked where the pane is built, patch 0006). A pane is as wide as
// its bar and a border on each side.
inline constexpr int kPageBarSplitPaneBorder = 5;
// The narrowest pane whose bar shows a security warning beside the page
// controls button. In a row too tight for the floors, the leading pane takes
// what it needs from the others only while they keep this much.
inline constexpr int kPageBarPaneEssential = 2 * kPageBarSplitPaneBorder + 2 * kPageBarPadding +
                                             (kPageBarButton + 2 * kPageBarGap) +
                                             (kPageBarButton + kPageBarGap);

// Bars show in normal windows: not in popups, apps, PWAs, DevTools windows or
// Quick Windows (none of them is a normal window), not while a page or an
// extension is full screen (a video or an element), and not in a kiosk.
// Window full screen keeps them.
inline bool WindowUsesPageBars(bool normal_window, bool content_fullscreen, bool kiosk) {
  return normal_window && !content_fullscreen && !kiosk;
}

// A split row's top margin: its panes draw their own border above each bar, so
// the margin is that much less than the page card's, and the first bar starts
// where a single page's does.
inline int PageBarSplitTopMargin(int card_inset) {
  return std::max(0, card_inset - kPageBarSplitPaneBorder);
}
// How far below the top of the page area the first bar starts. It differs
// between one page and a split only where the card has less margin than a
// split pane's border (the page frame edge to edge).
inline int PageBarTop(int card_inset, bool split) {
  return split ? PageBarSplitTopMargin(card_inset) + kPageBarSplitPaneBorder : std::max(0, card_inset);
}
// The height of the window's top area beside the first bar: the bar and, above
// and below it, the distance it starts at. The window buttons and the sidebar
// header are centred in it, and so on the bar.
inline int PageBarHeaderHeight(int bar_top) {
  return 2 * std::max(0, bar_top) + kPageBarHeight;
}

// The narrowest leading pane (a pane width) whose bar holds what it can't give
// up: the window buttons' room while they lie over it (also when they only show
// at the corner), the sidebar toggle, "Private", a security warning and the page
// controls button.
inline int PageBarFirstPaneNeed(int buttons_room, bool toggle, bool private_window) {
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  return kPageBarPaneEssential + std::max(0, buttons_room) + (toggle ? kSlot : 0) +
         (private_window ? kSlot : 0);
}

// --- Narrow panes --------------------------------------------------------------
// The site's content-setting icons (blocked pop-ups, camera and the like) the
// bar shows itself. No bar shows a download icon: the permission to download
// several files is in Page Controls, whose dot says it is there.
inline bool PageBarShowsContentSetting(toolbar_ui_api::mojom::ContentSettingImageType type) {
  return type != toolbar_ui_api::mojom::ContentSettingImageType::kAutomaticDownloads;
}

struct PageBarRequest {
  int width = 0;             // The bar's width.
  int leading = 0;           // Room the window buttons take at its leading end (on Windows, its trailing one: the sums are the same).
  bool closable = false;     // A pane with its own close button (crescent/split_row.h SplitPageShowsClose).
  bool toggle = false;       // The sidebar toggle (first bar, sidebar hidden).
  int private_width = 0;     // The "Private" label with its text; 0 when none.
  bool quote = false;        // Text is selected: Copy Quote.
  bool warning = false;      // Not secure or dangerous.
  bool capture = false;      // The bar must say its page is recording or shared.
  bool shield = false;       // Blocking ads, trackers and cookie banners has a shield for this page (content_blocking_policy.h ShieldVisible).
  int icons = 0;             // Page-action and site icons that want the bar.
  int icons_width = 0;       // The width they take, gaps included.
  int extensions = 0;        // The extensions the person keeps in the toolbar (the active page's bar).
};

struct PageBarPlan {
  bool toggle = false;
  bool private_label = false;  // Stays while there is room for anything.
  bool private_text = false;  // Otherwise the label is its icon only.
  bool back = false;
  bool forward = false;
  bool reload = false;
  bool quote = false;
  bool link = false;          // The copy-link icon (never with a warning).
  bool warning = false;       // The warning icon; it never goes.
  bool warning_text = false;
  bool capture = false;       // The recording or sharing icon; it yields only to a warning.
  bool shield = false;        // The blocking shield, before the site button; where the bar has no room for it the command bar's command does the same.
  bool address = false;       // May show, if it fits (FitPageAddress).
  bool icons = false;         // Otherwise they are in the site panel.
  bool site = true;           // Goes only to keep a warning, the capture icon or "Private" clear.
  bool split_button = false;  // Otherwise the split actions are in the panel.
  bool close = false;
  int extensions = 0;         // How many of the extensions' icons show, from the first; the others are in the site panel, as all are.
};

// Widths below which each part leaves the bar, measured without the room the
// window buttons, the sidebar toggle and the private label take.
inline constexpr int kPageBarWarningTextWidth = 300;
inline constexpr int kPageBarIconsWidth = 250;
inline constexpr int kPageBarLinkWidth = 235;
inline constexpr int kPageBarShieldWidth = 215;
inline constexpr int kPageBarForwardWidth = 225;
inline constexpr int kPageBarReloadWidth = 195;
inline constexpr int kPageBarSplitWidth = 165;
inline constexpr int kPageBarCloseWidth = 150;
inline constexpr int kPageBarBackWidth = 135;
inline constexpr int kPageBarAddressWidth = 100;
// What the extensions' icons leave the middle of the bar: the link icon and an
// address of about 18 letters. The same for every page, so that the icons do not
// come and go with the length of an address.
inline constexpr int kPageBarExtensionsLeave = 160;

// What the plan's buttons, chips and icons take along the bar, the window
// buttons' room included; the link or warning and the address in the middle
// are not counted.
inline int PageBarUsedWidth(const PageBarRequest& r, const PageBarPlan& p) {
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  const int buttons = p.toggle + p.back + p.forward + p.reload + p.quote + p.capture + p.shield + p.site +
                      p.split_button + p.close;
  int used = 2 * kPageBarPadding + r.leading + buttons * kSlot;
  if (p.private_label) used += p.private_text ? r.private_width : kSlot;
  if (p.icons) used += r.icons_width;
  return used + p.extensions * kSlot;
}
// Whether those parts and the warning's icon fit with none over another.
inline bool PageBarFits(const PageBarRequest& r, const PageBarPlan& p) {
  const int warning = p.warning ? kPageBarButton + 2 * kPageBarGap : 0;
  return PageBarUsedWidth(r, p) + warning <= r.width;
}

inline PageBarPlan PlanPageBar(const PageBarRequest& r) {
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  PageBarPlan plan;
  plan.toggle = r.toggle;
  int width = r.width - r.leading - (r.toggle ? kSlot : 0);
  if (r.private_width > 0) {
    plan.private_label = true;
    plan.private_text = width - r.private_width >= kPageBarIconsWidth;
    width -= plan.private_text ? r.private_width : kSlot;
  }
  // Copy Quote is temporary and outranks Forward and Reload, which leave one
  // button's width earlier while it shows.
  const int after_quote = width - (r.quote ? kSlot : 0);
  plan.quote = r.quote && width >= kPageBarBackWidth;
  plan.forward = after_quote >= kPageBarForwardWidth;
  plan.reload = after_quote >= kPageBarReloadWidth;
  plan.back = width >= kPageBarBackWidth;
  plan.split_button = width >= kPageBarSplitWidth;
  plan.close = r.closable && width >= kPageBarCloseWidth;
  plan.warning = r.warning;
  plan.warning_text = r.warning && width >= kPageBarWarningTextWidth;
  plan.link = !r.warning && width >= kPageBarLinkWidth;
  // The icons need their own room beside a readable address.
  plan.icons = r.icons > 0 && width >= kPageBarIconsWidth &&
               width - r.icons * kSlot >= kPageBarForwardWidth;
  plan.address = width >= kPageBarAddressWidth;
  plan.capture = r.capture;
  plan.shield = r.shield && width >= kPageBarShieldWidth;
  // Whatever the widths above allowed, nothing may lie over anything else: parts
  // leave, the most dispensable first, until the rest fit. A warning never
  // leaves. The capture icon goes only where it would push the warning under
  // something, in a row too narrow for any floor (the sidebar's row still
  // shows the recording).
  for (bool* part : {&plan.icons, &plan.shield, &plan.forward, &plan.reload, &plan.split_button, &plan.back, &plan.quote,
                     &plan.close, &plan.private_text, &plan.toggle, &plan.site, &plan.private_label,
                     plan.warning ? &plan.capture : nullptr}) {
    if (PageBarFits(r, plan)) break;
    if (part) *part = false;
  }
  return plan;
}

// How many of the extensions' icons `plan`, final but for them, has room for:
// they take only what the address does not need, and push nothing out.
inline int PageBarExtensionsShown(const PageBarRequest& r, PageBarPlan plan) {
  if (!plan.address || !plan.site) return 0;
  plan.extensions = 0;
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  return std::clamp((r.width - PageBarUsedWidth(r, plan) - kPageBarExtensionsLeave) / kSlot, 0, std::max(0, r.extensions));
}

// A pane too narrow for the domain gives up one more thing for it, the most
// dispensable first (each stays in the site panel): the link icon, Forward,
// Reload, Split View, then Back (the blocking shield after the link icon). Close, the site button, a warning, the capture
// icon and Copy Quote stay. False when nothing is left to give.
inline bool GivePageAddressRoom(PageBarPlan& plan) {
  for (bool* part : {&plan.link, &plan.shield, &plan.forward, &plan.reload, &plan.split_button, &plan.back}) {
    if (*part) {
      *part = false;
      return true;
    }
  }
  return false;
}

// --- The extensions ------------------------------------------------------------
// Which extensions show is Chromium's own list of pinned ones, in its order; a
// new one joins it as Chromium decides (ToolbarActionsModel: it is shown).
// Before the bars had icons nobody could see that list, so an extension that is
// not on it was not hidden by anybody: a Profile's first start with the icons
// puts them all on it, once, by name after the ones that are there. The ones
// Chromium had put on it and somebody took off stay hidden.
struct InstalledExtension {
  std::string id;
  std::u16string name;
  bool shown = false;
  bool taken_off = false;  // It was shown when it was installed, and is not now.
};
inline std::vector<std::string> ExtensionsToShowAtFirst(std::vector<InstalledExtension> installed) {
  std::ranges::sort(installed, [](const InstalledExtension& a, const InstalledExtension& b) {
    return std::pair(base::i18n::ToLower(a.name), a.id) < std::pair(base::i18n::ToLower(b.name), b.id);
  });
  std::vector<std::string> ids;
  for (const InstalledExtension& extension : installed)
    if (!extension.shown && !extension.taken_off) ids.push_back(extension.id);
  return ids;
}
// Where an icon dropped before the icon at `before` (the number of icons: after
// the last) lands, when it was at `from`: its own place counts out.
inline int ExtensionDropPlace(int from, int before) { return before > from ? before - 1 : before; }
// The gap between the icons that `x`, along them, is nearest to: 0 before the first.
inline int ExtensionDropGap(int x, int shown) {
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  return std::clamp((x + kSlot / 2) / kSlot, 0, std::max(0, shown));
}

// --- The address ---------------------------------------------------------------
inline constexpr char16_t kPageAddressPlaceholder[] = u"Search or Enter URL…";

struct PageAddress {
  std::u16string label;
  bool is_host = false;  // A site's host name, shortened from its start only.
};

// The URL whose host names the page: a blob: page's is that of the web origin
// that made it (empty when it has none); every other page's its own.
inline GURL PageBarHostURL(const GURL& url) {
  if (!url.SchemeIsBlob()) return url;
  const GURL origin = url::Origin::Create(url).GetURL();
  return origin.SchemeIsHTTPOrHTTPS() ? origin : GURL();
}

// The host of `url` as people read it: international names only where they are
// safe, and without a "www." that stands before the registered domain. Where
// "www." is part of that domain (www.github.io) or the name has none (an
// intranet host), it stays.
inline std::u16string PageBarHost(const GURL& url) {
  if (!url.has_host()) return std::u16string();
  return url_formatter::IDNToUnicode(url_formatter::StripWWW(std::string(url.host())));
}

// A blank page keeps the mark of one Crescent opened (crescent/command_bar.h)
// only across the browser's own blank navigation: anything else, a script's
// above all, ends it.
inline bool KeepsBlankPaneMark(const GURL& url, bool renderer_initiated) {
  return !renderer_initiated && url.IsAboutBlank();
}

// What the bar shows for the page at `url`. `formatted_host` is PageBarHost of
// PageBarHostURL(url). `crescent_blank` is a blank page Crescent itself opened
// and nothing has touched, such as a new split pane waiting for the command
// bar: only that and the Start Page ask for an address, so a page can't pass
// for one by opening an empty window and writing on it. Never a path, query,
// user name or password.
inline PageAddress PageBarAddress(const GURL& url, std::u16string_view formatted_host,
                                  bool crescent_blank) {
  if (IsNewTabPageURL(url)) return {kPageAddressPlaceholder, false};
  // A window a page opened has an empty address until something loads in it.
  if (url.is_empty() || url.IsAboutBlank())
    return {crescent_blank ? kPageAddressPlaceholder : u"about:blank", false};
  if (!url.is_valid()) return {u"Page", false};
  if (url.SchemeIs("view-source")) return {u"View source", false};
  if (url.SchemeIs("data")) return {u"Data page", false};
  if (url.SchemeIsFile()) return {u"Local file", false};
  if (url.SchemeIsBlob()) {
    if (formatted_host.empty()) return {u"Blob page", false};
    return {std::u16string(formatted_host), true};
  }
  if (url.SchemeIs("chrome-extension")) return {u"Extension page", false};
  if (url.SchemeIs("chrome") || url.SchemeIs("chrome-untrusted") || url.SchemeIs("devtools")) {
    // The page's own scheme: a chrome-untrusted:// page (the browser's untrusted WebUI) is not a chrome:// one.
    std::u16string label(url.scheme().begin(), url.scheme().end());
    label.append(u"://");
    label.append(formatted_host);
    return {label, false};
  }
  if (!url.has_host() || formatted_host.empty()) return {u"Page", false};
  return {std::u16string(formatted_host), true};
}

// The length of the end of `label` that holds its last `labels` dot-separated
// parts (the registrable domain). 0 or too many parts keeps the whole label.
inline size_t PageAddressKeep(std::u16string_view label, int labels) {
  if (labels <= 0) return label.size();
  size_t at = label.size();
  for (int i = 0; i < labels; ++i) {
    if (at == 0) return label.size();
    const size_t dot = label.rfind(u'.', at - 1);
    if (dot == std::u16string_view::npos) return label.size();
    at = dot;
  }
  return label.size() - at - 1;
}

// The text for `available` pixels: the whole label, else its end behind an
// ellipsis, never losing the last `keep` characters (a host's registrable
// domain); empty when even that is too wide, or when a label that is not a
// host does not fit. A bar shows no truncated host that hides whose it is.
inline std::u16string FitPageAddress(const PageAddress& address, size_t keep, int available,
                                     base::FunctionRef<int(std::u16string_view)> width) {
  if (address.label.empty() || available <= 0) return {};
  if (width(address.label) <= available) return address.label;
  if (!address.is_host || keep >= address.label.size()) return {};
  for (size_t cut = 1; cut + keep <= address.label.size(); ++cut) {
    const char16_t next = address.label[cut];
    if (next >= 0xDC00 && next <= 0xDFFF) continue;  // Inside a surrogate pair.
    std::u16string shortened = u"…" + address.label.substr(cut);
    if (width(shortened) <= available) return shortened;
  }
  return {};
}

// Where an address `content` wide goes in a bar `bar` wide whose buttons take
// [0, leading_end) and [trailing_start, bar): centred on the bar, moved off
// centre before it is shortened. Returns {x, the width it may use}.
struct PageAddressSlot {
  int x = 0;
  int width = 0;
};
inline PageAddressSlot PlacePageAddress(int bar, int leading_end, int trailing_start, int content) {
  const int room = std::max(0, trailing_start - leading_end);
  const int width = std::clamp(content, 0, room);
  const int x = std::clamp((bar - width) / 2, leading_end, std::max(leading_end, trailing_start - width));
  return {x, width};
}

// --- Security ------------------------------------------------------------------
// kBroken: a connection Chromium calls dangerous (a certificate error, say)
// though no site is flagged as malicious: "Not secure", in the warning colour.
enum class PageWarning { kNone, kNotSecure, kBroken, kDangerous };
inline const char16_t* PageWarningText(PageWarning warning) {
  switch (warning) {
    case PageWarning::kNone: return u"";
    case PageWarning::kNotSecure:
    case PageWarning::kBroken: return u"Not secure";
    case PageWarning::kDangerous: return u"Dangerous";
  }
}

// --- Recording and sharing ---------------------------------------------------
// The tab alerts a page bar shows itself: the page's camera or microphone in
// use, and its content or the screen being shared. Every bar shows its own
// page's, active or not.
inline bool IsPageCaptureAlert(tabs::TabAlert alert) {
  switch (alert) {
    case tabs::TabAlert::kMediaRecording:
    case tabs::TabAlert::kAudioRecording:
    case tabs::TabAlert::kVideoRecording:
    case tabs::TabAlert::kTabCapturing:
    case tabs::TabAlert::kDesktopCapturing:
      return true;
    default:
      return false;
  }
}
inline bool IsCameraOrMicrophoneAlert(tabs::TabAlert alert) {
  return alert == tabs::TabAlert::kMediaRecording || alert == tabs::TabAlert::kAudioRecording ||
         alert == tabs::TabAlert::kVideoRecording;
}
// Whether the bar needs its own icon for `alert`: not where the camera and
// microphone icon beside the page controls button already says the same.
inline bool PageBarNeedsCaptureIcon(std::optional<tabs::TabAlert> alert, bool camera_icon_shown) {
  return alert && IsPageCaptureAlert(*alert) && !(camera_icon_shown && IsCameraOrMicrophoneAlert(*alert));
}

// --- Accessible names ----------------------------------------------------------
inline std::u16string DecimalDigits(int value) {
  std::u16string digits;
  do {
    digits.insert(digits.begin(), static_cast<char16_t>(u'0' + value % 10));
    value /= 10;
  } while (value > 0);
  return digits;
}
// `view` counts from 1.
inline std::u16string PageBarAccessibleName(int view, int views) {
  if (views <= 1) return u"Page toolbar";
  return u"Page toolbar, view " + DecimalDigits(view) + u" of " + DecimalDigits(views);
}
inline std::u16string PageAddressAccessibleName(std::u16string_view label, PageWarning warning) {
  std::u16string name = u"Address, " + std::u16string(label);
  if (warning != PageWarning::kNone) name += std::u16string(u", ") + PageWarningText(warning);
  return name;
}

// The page controls button's name: what it is, the address where the bar has no
// room for its own (`address`), and what its dot says waits in the panel, in
// each icon's words.
inline std::u16string PageControlsName(std::u16string_view address, const std::vector<std::u16string>& waiting) {
  std::u16string name = u"Page Controls";
  if (!address.empty()) name += u", " + std::u16string(address);
  for (const std::u16string& item : waiting)
    if (!item.empty()) name += u", " + item;
  return name;
}

// --- The split button's menu ---------------------------------------------------
enum class PageSplitAction {
  kSeparator,
  kMoveEarlier,  // Toward the first page.
  kMoveLater,
  kAddAfter,
  kAddBefore,
  kSeparate,     // This page leaves the split; the others stay.
  kConvert,      // Side by side <-> stacked.
  kCopyLinks,
};
struct PageSplitItem {
  PageSplitAction action = PageSplitAction::kSeparator;
  const char16_t* label = u"";
  bool enabled = true;
};
// Whether a page can be added beside one of `pages` (1 when not split): none
// beside a pinned page, split or not, and none in a full split.
inline bool PageCanTakeSplitNeighbour(bool pinned, int pages, int max_pages) {
  return !pinned && pages < max_pages;
}

// The menu for the page at `position` of `pages` (1 when not split), `pinned`
// when that page is. In a right-to-left window a side-by-side split is
// mirrored, so the page before is the one to the right.
inline std::vector<PageSplitItem> PageSplitMenu(int pages, int position, bool stacked, bool rtl,
                                                bool pinned, int max_pages) {
  using A = PageSplitAction;
  const bool can_add = PageCanTakeSplitNeighbour(pinned, pages, max_pages);
  const bool mirrored = rtl && !stacked;
  const PageSplitItem add_forward{mirrored ? A::kAddBefore : A::kAddAfter,
                                  stacked ? u"Add Split Below" : u"Add Right Split", can_add};
  const PageSplitItem add_backward{mirrored ? A::kAddAfter : A::kAddBefore,
                                   stacked ? u"Add Split Above" : u"Add Left Split", can_add};
  if (pages <= 1) return {add_forward, add_backward};
  const bool has_earlier = position > 0;
  const bool has_later = position + 1 < pages;
  const PageSplitItem move_backward{mirrored ? A::kMoveLater : A::kMoveEarlier,
                                    stacked ? u"Move Up" : u"Move Left",
                                    mirrored ? has_later : has_earlier};
  const PageSplitItem move_forward{mirrored ? A::kMoveEarlier : A::kMoveLater,
                                   stacked ? u"Move Down" : u"Move Right",
                                   mirrored ? has_earlier : has_later};
  return {move_backward,
          move_forward,
          {},
          add_forward,
          add_backward,
          {},
          {A::kSeparate, u"Separate Tab from Split", true},
          {A::kConvert, stacked ? u"Convert to Horizontal Split View" : u"Convert to Vertical Split View", true},
          {},
          {A::kCopyLinks, u"Copy Split Links", true}};
}

// --- Window buttons ------------------------------------------------------------
// The room the window buttons at the window's leading corner take from a bar
// there: how far the bar's contents start from its leading edge. `buttons` and
// `bar` are in the window's coordinates; `on_right` mirrors (a right-to-left
// system puts them top right).
inline int PageBarWindowButtonsRoom(const gfx::Rect& buttons, const gfx::Rect& bar, bool on_right) {
  constexpr int kClear = 10;
  if (buttons.IsEmpty() || bar.IsEmpty() || bar.y() >= buttons.bottom()) return 0;
  const int room = on_right ? bar.right() - (buttons.x() - kClear) : buttons.right() + kClear - bar.x();
  return std::clamp(room, 0, bar.width());
}

// With the sidebar hidden the window buttons are hidden too, as in Arc. They
// show when the pointer reaches the window's top corner: its outer edge beside
// the first bar, or the top edge over their place. Hovering the sidebar toggle
// at the bar's start must not show them, or they would push it away from under
// the pointer.
inline bool InWindowButtonsTrigger(const gfx::Point& pointer, int window_width, int header_height,
                                   int buttons_width, bool on_right) {
  const int x = on_right ? window_width - 1 - pointer.x() : pointer.x();
  if (x < 0 || pointer.y() < 0) return false;
  constexpr int kEdge = 8, kTop = 6;
  return (x < kEdge && pointer.y() < header_height) ||
         (pointer.y() < kTop && x < buttons_width + kEdge);
}
// Once shown they stay while the pointer is on or near them.
inline bool InWindowButtonsKeep(const gfx::Point& pointer, int window_width, int header_height,
                                int buttons_width, bool on_right) {
  const int x = on_right ? window_width - 1 - pointer.x() : pointer.x();
  return x >= 0 && pointer.y() >= 0 && x < buttons_width + 24 && pointer.y() < header_height + 6;
}

}  // namespace crescent
