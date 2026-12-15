// Copyright 2026 Crescent Authors. MIT License.
// The recent-tab switcher (hold ⌃Tab, as in Arc; port plan backlog item 3):
// the order of the window's tabs by recent use, and the switching session.
// Pure; tested in sidebar_policy_smoke. The views side is crescent/tab_switcher.cc.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "base/time/time.h"

namespace crescent {

// Up to five cards, as in Crest.
inline constexpr size_t kTabSwitcherLimit = 5;
// Releasing ⌃ sooner just switches to the previous tab; holding it longer
// shows the cards.
inline constexpr base::TimeDelta kTabSwitcherRevealDelay = base::Milliseconds(100);

// One tab as the recent-tab list sees it.
struct RecentTabFacts {
  int id = 0;  // The caller's handle for the tab.
  // When the tab last had focus (Chromium's own ⌃Tab MRU uses the same: the
  // tab lifecycle unit's last focused time).
  base::Time last_active;
  int split = -1;  // The tabs of one split share a key; -1: not split.
  bool visible = true;  // Shown in the window's Space (Favorites always are).
  bool active = false;
};

// What ⌃Tab ranks a tab by: when the person last had it in front (`viewed_ms`,
// 0 for never, which comes after every tab they have, in the strip's order). A
// tab of a session saved before that was kept goes by Chromium's own time,
// `focused`, which a tab never shown has too.
inline base::Time SwitcherRecency(std::optional<int64_t> viewed_ms, base::Time focused) {
  if (!viewed_ms) return focused;
  return *viewed_ms > 0 ? base::Time::FromMillisecondsSinceUnixEpoch(*viewed_ms) : base::Time();
}

// The window's tabs by recent use, the active one first. A split counts once
// (its most recent pane, or the active one), and tabs of other Spaces are
// left out.
inline std::vector<int> RecentTabOrder(std::vector<RecentTabFacts> tabs, size_t limit) {
  std::erase_if(tabs, [](const RecentTabFacts& tab) { return !tab.visible; });
  std::stable_sort(tabs.begin(), tabs.end(), [](const RecentTabFacts& a, const RecentTabFacts& b) {
    if (a.active != b.active) return a.active;
    return a.last_active > b.last_active;
  });
  std::vector<int> order;
  std::vector<int> splits;
  for (const RecentTabFacts& tab : tabs) {
    if (order.size() == limit) break;
    if (tab.split >= 0) {
      if (std::ranges::contains(splits, tab.split)) continue;
      splits.push_back(tab.split);
    }
    order.push_back(tab.id);
  }
  return order;
}

// One switching session over `count` tabs in RecentTabOrder (the active tab
// is item 0). ⌃Tab starts on the previous tab; ⌃⇧Tab on the one used longest
// ago. Further presses and the arrow keys move round the list.
class TabSwitcherSession {
 public:
  TabSwitcherSession(size_t count, bool forward) : count_(count) {
    if (count_ > 1) highlight_ = forward ? 1 : count_ - 1;
  }

  void Step(bool forward) {
    if (count_ < 2) return;
    highlight_ = forward ? (highlight_ + 1) % count_ : (highlight_ + count_ - 1) % count_;
  }
  void Choose(size_t index) {
    if (index < count_) highlight_ = index;
  }
  size_t highlight() const { return highlight_; }
  size_t count() const { return count_; }
  // The tab to switch to when the session ends, unless it's the active one.
  std::optional<size_t> Target() const {
    return highlight_ != 0 && highlight_ < count_ ? std::optional<size_t>(highlight_) : std::nullopt;
  }

 private:
  size_t count_;
  size_t highlight_ = 0;
};


// ---------------------------------------------------------------- previews --

// A card shows a picture of the page above its title when the tab has one (a loaded page whose thumbnail the browser has
// captured: Chromium captures it as the tab is switched away from). The picture keeps the page's own proportions inside a
// fixed box, so a tall page and a wide one take the same room.
inline constexpr int kSwitcherPreviewWidth = 144;
inline constexpr int kSwitcherPreviewHeight = 90;

struct PreviewFit {
  int width = 0, height = 0;
  bool operator==(const PreviewFit&) const = default;
};
// The size a `source_width` x `source_height` picture is drawn at, filling the box on its shorter side and centred (the
// excess is cropped, as a page's top is what shows); {0, 0} when there is no picture.
inline PreviewFit FitPreview(int source_width, int source_height, int box_width = kSwitcherPreviewWidth,
                             int box_height = kSwitcherPreviewHeight) {
  if (source_width <= 0 || source_height <= 0 || box_width <= 0 || box_height <= 0) return {};
  // Scale so both sides cover the box.
  const double scale = std::max(static_cast<double>(box_width) / source_width, static_cast<double>(box_height) / source_height);
  return {std::max(box_width, static_cast<int>(source_width * scale + 0.5)),
          std::max(box_height, static_cast<int>(source_height * scale + 0.5))};
}


// ------------------------------------------------------------ live refresh --

// While the cards show, they refresh this often: the picture of the page in front (the browser's stored picture of it is
// from when it was last switched away from), and every card's title and icon.
inline constexpr base::TimeDelta kSwitcherRefreshPeriod = base::Milliseconds(700);

// What to copy of the page in front for its card, in the view's own coordinates: the part of it the picture box shows (its
// shape: the top of a tall page, the middle of a wide one), and the size to copy it at, at most twice the box's size (sharp
// on a 2x display; the card scales it again to fit) and never enlarged. Empty for a view with no size.
struct SwitcherCapture {
  int x = 0, y = 0, width = 0, height = 0;  // the part of the view
  int out_width = 0, out_height = 0;        // what it is copied to
  bool operator==(const SwitcherCapture&) const = default;
};
inline SwitcherCapture SwitcherCaptureFor(int view_width, int view_height) {
  if (view_width <= 0 || view_height <= 0) return {};
  SwitcherCapture capture;
  // The box's proportions: kSwitcherPreviewWidth : kSwitcherPreviewHeight.
  if (static_cast<long long>(view_width) * kSwitcherPreviewHeight >
      static_cast<long long>(view_height) * kSwitcherPreviewWidth) {
    capture.height = view_height;  // wide: all its height, the middle of its width
    capture.width = std::max(1, static_cast<int>(static_cast<long long>(view_height) * kSwitcherPreviewWidth / kSwitcherPreviewHeight));
    capture.x = (view_width - capture.width) / 2;
  } else {
    capture.width = view_width;  // tall or equal: all its width, the top of its height
    capture.height = std::max(1, static_cast<int>(static_cast<long long>(view_width) * kSwitcherPreviewHeight / kSwitcherPreviewWidth));
    capture.height = std::min(capture.height, view_height);
  }
  capture.out_width = std::min(capture.width, 2 * kSwitcherPreviewWidth);
  capture.out_height = std::max(1, std::min(capture.height, static_cast<int>(static_cast<long long>(capture.out_width) * kSwitcherPreviewHeight / kSwitcherPreviewWidth)));
  return capture;
}

}  // namespace crescent
