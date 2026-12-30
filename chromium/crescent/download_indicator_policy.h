// Copyright 2026 Crescent Authors. MIT License.
// The download indicator, as in Arc: a file drops into the sidebar's bottom
// left button (the tab strip's with tabs on top), which counts the downloads
// running; with the sidebar hidden the file drops into the window's bottom
// corner on the sidebar's side, where the count shows while downloads run.
// While a download runs, and after it until the list was looked at, the button
// is a download arrow in a ring that fills. The hover list shows the downloads,
// newest first, by day, inside the sidebar for the sidebar's button. Pure
// rules, tested by sidebar_policy_smoke (DOWNLOAD_INDICATOR_PASS,
// DOWNLOAD_RING_PASS, SIDEBAR_DOWNLOADS_LIST_PASS); the views are
// crescent/download_indicator.cc and crescent/library_views.cc.
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "crescent/themes.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"

namespace crescent {

// --------------------------------------------------------------- counting --

// What the indicator needs to know of one download.
struct DownloadActivity {
  bool in_progress = false;
  bool paused = false;
  bool held = false;               // Waits for Keep or Discard, or is blocked.
  bool awaiting_target = false;    // No place to save it yet (the Save panel is open).
  bool transient = false;          // The browser's own, never listed.
  bool extension_install = false;  // An extension's package on its way to being installed.
};

// A download the button counts: one transferring now, to a place it has. A
// paused one waits for the person, a held one for their choice, and one waiting
// at the Save panel hasn't started as far as they can tell (Chromium's own
// button doesn't show it either).
inline bool CountsAsActive(const DownloadActivity& download) {
  return download.in_progress && !download.paused && !download.held && !download.awaiting_target &&
         !download.transient && !download.extension_install;
}

// The badge: nothing at none, "99+" beyond two digits.
inline std::u16string DownloadBadgeText(int count) {
  if (count <= 0) return std::u16string();
  if (count > 99) return u"99+";
  return base::NumberToString16(count);
}

// The button's accessible name: its own, how many downloads run, how many wait
// for a choice (crescent/download_choices.h), and whether one finished since the
// list was looked at.
inline std::u16string DownloadButtonName(std::u16string_view name, int count, int waiting = 0, bool finished = false) {
  std::u16string spoken(name);
  if (count > 0)
    spoken += u", " + base::NumberToString16(count) + (count == 1 ? u" download" : u" downloads") + u" in progress";
  if (waiting > 0) {
    spoken += u", " + base::NumberToString16(waiting) +
              (waiting == 1 ? u" download needs your choice" : u" downloads need your choice");
  }
  if (finished && count <= 0 && waiting <= 0) spoken += u", download finished";
  return spoken;
}

// ------------------------------------------------------------- the ring --

// A download under way, as the ring needs it.
struct DownloadUnderWay {
  int64_t started = 0;  // Microseconds: a later one is higher in the list.
  bool paused = false;
  int64_t received = 0;
  int64_t total = 0;  // 0: the server didn't say.
};

// What the ring around a download button shows: the progress of the first
// download in the list that runs (the newest), of a paused one when none runs,
// and a full ring once one has finished, until the list was looked at.
struct DownloadRing {
  enum class State { kNone, kRunning, kPaused, kFinished };
  State state = State::kNone;
  // How much of the ring is filled, 0 to 1. nullopt: nobody knows, it turns.
  std::optional<double> filled;
  bool shown() const { return state != State::kNone; }
  friend bool operator==(const DownloadRing&, const DownloadRing&) = default;
};
inline std::optional<double> DownloadFilled(const DownloadUnderWay& download) {
  if (download.total <= 0) return std::nullopt;
  return std::clamp(static_cast<double>(download.received) / static_cast<double>(download.total), 0.0, 1.0);
}
inline DownloadRing DownloadRingOf(const std::vector<DownloadUnderWay>& under_way, bool finished_unseen) {
  const DownloadUnderWay* first = nullptr;
  for (const DownloadUnderWay& download : under_way) {
    if (!first || (first->paused && !download.paused) ||
        (first->paused == download.paused && download.started > first->started))
      first = &download;
  }
  if (first) {
    const std::optional<double> filled = DownloadFilled(*first);
    // A paused one of unknown length has nothing to turn for.
    if (first->paused) return {DownloadRing::State::kPaused, filled.value_or(0.0)};
    return {DownloadRing::State::kRunning, filled};
  }
  if (finished_unseen) return {DownloadRing::State::kFinished, 1.0};
  return {};
}
// The ring says that one download runs: the count joins it from the second on.
inline bool ShowsDownloadCount(int count, bool ring) { return count > (ring ? 1 : 0); }
// The ring moves to a new amount in this time (downloads report about twice a
// second), so that it fills instead of jumping.
inline constexpr base::TimeDelta kDownloadRingStep = base::Milliseconds(450);

// ------------------------------------------------------------- the list --

// How many downloads the hover list holds, unless more than that are under way;
// a search or a filter looks through all of them. All Downloads has the rest.
inline constexpr size_t kRecentDownloads = 60;

// The rows of the hover list. `under_way` says, for every listed download
// newest first, whether it is unfinished (running, paused or held): each of
// those shows, then the newest of the others until there are `limit` rows.
// The result indexes `under_way`, newest first.
inline std::vector<size_t> RecentDownloadRows(const std::vector<bool>& under_way, size_t limit = kRecentDownloads) {
  const size_t running = static_cast<size_t>(std::count(under_way.begin(), under_way.end(), true));
  size_t others = limit > running ? limit - running : 0;
  std::vector<size_t> rows;
  for (size_t i = 0; i < under_way.size(); ++i) {
    if (!under_way[i]) {
      if (!others) continue;
      --others;
    }
    rows.push_back(i);
  }
  return rows;
}

// The list's groups.
inline std::u16string_view DownloadGroupName(bool today) { return today ? u"Today" : u"Earlier"; }

// The second line of a finished download: when it started, and the site it came
// from (`site`, empty when nobody knows). `date` is the day, for the ones of
// another day.
inline std::u16string DownloadWhereFrom(std::optional<base::TimeDelta> age, bool today, std::u16string_view date,
                                        std::u16string_view site) {
  std::u16string when;
  if (!age) {
    when = u"Earlier";
  } else if (!today && *age >= base::TimeDelta()) {
    when = date;
  } else if (*age < base::Minutes(1)) {
    when = u"Just now";  // A clock set back, too.
  } else if (*age < base::Hours(1)) {
    when = base::NumberToString16(age->InMinutes()) + u" min ago";
  } else {
    when = base::NumberToString16(age->InHours()) + u" hr ago";
  }
  return site.empty() ? when : when + u" · " + std::u16string(site);
}

// The list opens this long after the pointer comes onto its button, and closes
// this long after it left both.
inline constexpr base::TimeDelta kDownloadListOpens = base::Milliseconds(350);
inline constexpr base::TimeDelta kDownloadListCloses = base::Milliseconds(450);

// When a download started, as the list says it. nullopt: not known.
inline std::u16string DownloadAgeText(std::optional<base::TimeDelta> age) {
  if (!age) return u"Earlier";
  const auto count = [](int64_t n, std::u16string_view unit) {
    return base::NumberToString16(n) + u" " + std::u16string(unit) + (n == 1 ? u"" : u"s") + u" ago";
  };
  if (*age < base::Minutes(1)) return u"Just now";  // A clock set back, too.
  if (*age < base::Hours(1)) return count(age->InMinutes(), u"minute");
  if (*age < base::Days(1)) return count(age->InHours(), u"hour");
  return count(age->InDays(), u"day");
}

// ----------------------------------------------- the list in the sidebar --

// The sidebar's Library button shows its list inside the sidebar, as Arc does:
// over the lowest rows, the sidebar's full width, standing on the footer, as
// tall as its rows up to a share of the sidebar (it scrolls beyond), in the
// sidebar's own backdrop, its top fading into the rows above. Tabs on top and
// the hidden sidebar's corner keep the bubble, and so does a sidebar too narrow
// for the list (collapsed).
inline constexpr int kSidebarListFade = 28;        // The fade at its top.
inline constexpr int kSidebarListMinWidth = 160;   // Narrower: the bubble.
inline constexpr int kSidebarListMaxPercent = 70;  // Of the sidebar's height.

// Whether the list opens in the sidebar, and stays there.
inline bool SidebarListFits(int sidebar_width, bool collapsed) {
  return !collapsed && sidebar_width >= kSidebarListMinWidth;
}

// The list's bounds in the sidebar, `sidebar` its size and `footer_top` the
// footer's top in it, for a list `wanted` tall. Never above the sidebar's top:
// an empty list still has room for its fade.
inline gfx::Rect SidebarListBounds(const gfx::Size& sidebar, int footer_top, int wanted) {
  const int bottom = std::clamp(footer_top, 0, std::max(0, sidebar.height()));
  const int most = std::min(bottom, std::max(0, sidebar.height()) * kSidebarListMaxPercent / 100);
  const int height = std::clamp(wanted, std::min(kSidebarListFade, most), most);
  return gfx::Rect(0, bottom - height, std::max(0, sidebar.width()), height);
}

// How tall the list is at least while the Now Playing card stands on the footer under it, from `card_top` on: all of the card is covered, fade and all,
// or half of it would look out from behind a short list.
inline int SidebarListOverCard(int wanted, int footer_top, int card_top) {
  return std::max(wanted, std::max(0, footer_top - card_top) + kSidebarListFade);
}

// ------------------------------------------------------------ the fly-in --

inline constexpr base::TimeDelta kDownloadFlightDuration = base::Milliseconds(650);
inline constexpr int kDownloadFlightSize = 44;  // The flying file's square.
// A page saving many files at once doesn't fill the window with them: one that
// starts this soon after another set off only counts.
inline constexpr base::TimeDelta kDownloadFlightGap = base::Milliseconds(150);

enum class DownloadFlightTarget {
  kNone,    // Nothing flies.
  kButton,  // Into the sidebar's or the tab strip's button.
  kCorner,  // Into the window's bottom corner on the sidebar's side.
};

struct DownloadFlightInput {
  bool reduced_motion = false;      // The computer asks for less motion.
  bool window_on_screen = true;     // Not minimized or hidden.
  bool content_fullscreen = false;  // A video or an extension has the screen.
  bool button_on_screen = false;    // The sidebar's or tab strip's button shows.
  bool vertical_tabs = true;        // The window has a sidebar (shown or hidden).
  std::optional<base::TimeTicks> last_flight;
  base::TimeTicks now;
};

// Where a new download's file flies. A hidden sidebar, or one showing the
// Library, has no button on screen: the file goes to the sidebar's corner.
inline DownloadFlightTarget DownloadFlightTo(const DownloadFlightInput& in) {
  if (in.reduced_motion || !in.window_on_screen || in.content_fullscreen) return DownloadFlightTarget::kNone;
  if (in.last_flight && in.now - *in.last_flight < kDownloadFlightGap) return DownloadFlightTarget::kNone;
  if (in.button_on_screen) return DownloadFlightTarget::kButton;
  return in.vertical_tabs ? DownloadFlightTarget::kCorner : DownloadFlightTarget::kNone;
}

// The flying file at one moment: its middle, size and opacity.
struct DownloadFlightFrame {
  gfx::PointF center;
  float scale = 1;
  float opacity = 1;
};

// The file at `t` (0 to 1) of its way from `start`, over the page, to `end`,
// the middle of what it drops into. It appears, heads across first and then
// drops faster and faster, shrinking into the button as it arrives.
inline DownloadFlightFrame DownloadFlightAt(const gfx::PointF& start, const gfx::PointF& end, double t) {
  t = std::clamp(t, 0.0, 1.0);
  const double across = 1.0 - (1.0 - t) * (1.0 - t);  // Fast, then slowing.
  const double drop = t * t;                          // Slow, then falling fast.
  DownloadFlightFrame frame;
  frame.center = gfx::PointF(static_cast<float>(start.x() + (end.x() - start.x()) * across),
                             static_cast<float>(start.y() + (end.y() - start.y()) * drop));
  constexpr double kAppear = 0.15, kShrink = 0.55, kEndScale = 0.3;
  frame.scale = static_cast<float>(t < kAppear ? 0.6 + 0.4 * (t / kAppear)
                                   : t < kShrink
                                       ? 1.0
                                       : 1.0 - (1.0 - kEndScale) * ((t - kShrink) / (1.0 - kShrink)));
  constexpr double kFadeIn = 0.1, kFadeOut = 0.85;
  frame.opacity = static_cast<float>(t < kFadeIn ? t / kFadeIn
                                     : t < kFadeOut ? 1.0 : (1.0 - t) / (1.0 - kFadeOut));
  return frame;
}

// ---------------------------------------------------- the hidden sidebar --

inline constexpr int kDownloadCornerWidth = 60;
inline constexpr int kDownloadCornerHeight = 32;
inline constexpr int kDownloadCornerInset = 10;  // From the window's two edges.

// The corner indicator in a window of `window` (its own coordinates): the
// bottom corner on the sidebar's side.
inline gfx::Rect DownloadCornerBounds(const gfx::Rect& window, bool on_right) {
  const int x = on_right ? window.right() - kDownloadCornerInset - kDownloadCornerWidth
                         : window.x() + kDownloadCornerInset;
  return gfx::Rect(x, window.bottom() - kDownloadCornerInset - kDownloadCornerHeight, kDownloadCornerWidth,
                   kDownloadCornerHeight);
}

struct DownloadCornerInput {
  bool sidebar_hidden = false;      // The sidebar is hidden in a normal window.
  bool card_shown = false;          // The sidebar shows over the page, with its button.
  bool content_fullscreen = false;
  int active = 0;                   // Downloads running.
  int waiting = 0;                  // Downloads waiting for a choice.
  bool list_open = false;           // The corner's list is open.
};

// The corner indicator shows while downloads run or wait for a choice and
// nothing else says so, and stays while its list is open, whatever the counts
// do meanwhile.
inline bool ShowsDownloadCorner(const DownloadCornerInput& in) {
  return in.sidebar_hidden && !in.card_shown && !in.content_fullscreen &&
         (in.active > 0 || in.waiting > 0 || in.list_open);
}

// A change of the counts needs a new window layout only when the corner has to
// come or go; the button paints its own count.
inline bool DownloadCornerNeedsLayout(const DownloadCornerInput& in, bool shown) {
  return ShowsDownloadCorner(in) != shown;
}

// Whether `point`, as the window is painted, is on the corner, whose layout
// bounds `corner` are mirrored in a right-to-left window `width` wide.
inline bool DownloadCornerContains(const gfx::Rect& corner, int width, bool right_to_left, gfx::Point point) {
  if (right_to_left) point.set_x(width - 1 - point.x());
  return corner.Contains(point);
}

// ---------------------------------------------------------------- colours --

struct DownloadBadgeColors {
  PrismColor fill = 0, text = 0;
};

// The count's badge: the theme's accent, or with Increase Contrast the theme's
// text colour. Its text is the ink that reads on it (4.5:1), with the fill
// moved away from that ink if neither reads.
inline DownloadBadgeColors DownloadBadge(const ThemeTokens& tokens, bool increase_contrast) {
  DownloadBadgeColors colors;
  colors.fill = (increase_contrast ? tokens.text : tokens.accent) | 0xFF000000u;
  colors.text = themecolor::InkOn(colors.fill);
  // A mid accent that neither ink reads on moves away from the ink until one does.
  colors.fill = themecolor::EnsureContrast(colors.fill, colors.text, 4.5,
                                           colors.text == 0xFFFFFFFFu ? 0xFF000000u : 0xFFFFFFFFu);
  return colors;
}

struct DownloadRingColors {
  PrismColor track = 0, fill = 0;
};

// The ring on `behind`: the theme's accent, moved away from `behind` until it
// reads on it (3:1, or 4.5:1 with Increase Contrast), over a track in the
// button's own ink.
inline DownloadRingColors DownloadRingLook(const ThemeTokens& tokens, PrismColor behind, PrismColor ink,
                                           bool increase_contrast) {
  behind |= 0xFF000000u;
  const PrismColor away = themecolor::Contrast(0xFFFFFFFFu, behind) >= themecolor::Contrast(0xFF000000u, behind)
                              ? 0xFFFFFFFFu : 0xFF000000u;
  const double minimum = increase_contrast ? 4.5 : 3.0;
  DownloadRingColors colors;
  colors.fill = themecolor::EnsureContrast(tokens.accent | 0xFF000000u, behind, minimum, away);
  if (themecolor::Contrast(colors.fill, behind) < minimum) colors.fill = away;
  colors.track = (ink & 0x00FFFFFFu) | (increase_contrast ? 0x66000000u : 0x33000000u);
  return colors;
}

// The warning mark on a download button while a download waits for a choice:
// amber, moved away from `behind` until it reads on it (3:1, or 4.5:1 with
// Increase Contrast), with an exclamation mark that reads on the amber.
inline DownloadBadgeColors DownloadWarningMark(PrismColor behind, bool increase_contrast) {
  constexpr PrismColor kAmber = 0xFFF2A60Cu;
  const PrismColor away = themecolor::Contrast(0xFFFFFFFFu, behind) >= themecolor::Contrast(0xFF000000u, behind)
                              ? 0xFFFFFFFFu : 0xFF000000u;
  const double minimum = increase_contrast ? 4.5 : 3.0;
  DownloadBadgeColors colors;
  colors.fill = themecolor::EnsureContrast(kAmber, behind, minimum, away);
  // A mid colour behind can need all of black or white.
  if (themecolor::Contrast(colors.fill, behind) < minimum) colors.fill = away;
  colors.text = themecolor::InkOn(colors.fill);
  return colors;
}

}  // namespace crescent
