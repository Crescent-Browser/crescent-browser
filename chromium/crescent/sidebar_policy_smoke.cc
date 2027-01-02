// Copyright 2026 Crescent Authors. MIT License.
// Collapsed-folder visibility, hover intent, the floating sidebar, the
// pinned outline order and the accessibility theme adjustment: pure policies,
// checked without a browser.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "crescent/theme_test_support.h"
#include "base/check.h"
#include "base/check_op.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/i18n/icu_util.h"
#include "build/build_config.h"
#include "crescent/bulk_tabs.h"
#include "crescent/collapsed_folder_policy.h"
#include "crescent/download_filter_policy.h"
#include "crescent/download_indicator_policy.h"
#include "crescent/download_names.h"
#include "crescent/drag_source_policy.h"
#include "crescent/floating_sidebar_policy.h"
#include "crescent/folder_sort_policy.h"
#include "crescent/hover_intent_policy.h"
#include "crescent/link_routing.h"
#include "crescent/live_feed.h"
#include "crescent/mission_control_policy.h"
#include "crescent/move_to_policy.h"
#include "crescent/now_playing_policy.h"
#include "crescent/page_capture_policy.h"
#include "crescent/peek_policy.h"
#include "crescent/sidebar_sticky_header.h"
#include "crescent/pinned_divider_policy.h"
#include "crescent/preview_look_policy.h"
#include "crescent/sidebar_reveal_policy.h"
#include "crescent/quick_window_policy.h"
#include "crescent/sidebar_keys.h"
#include "crescent/space_create_policy.h"
#include "crescent/space_delete_policy.h"
#include "crescent/hub_presence_read.h"
#include "crescent/sync_status_policy.h"
#include "crescent/split_row_policy.h"
#include "crescent/sidebar_outline.h"
#include "crescent/split_rejoin.h"
#include "crescent/snooze_policy.h"
#include "crescent/split_close_ledger.h"
#include "crescent/split_handle.h"
#include "crescent/split_layout.h"
#include "crescent/split_row.h"
#include "crescent/split_widths.h"
#include "crescent/start_page_policy.h"
#include "crescent/subtle_scroll_policy.h"
#include "crescent/row_rename_policy.h"
#include "crescent/sidebar_drop_resolver.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/sidebar_visible_band.h"
#include "crescent/space_card_footer_policy.h"
#include "crescent/space_title_row_policy.h"
#include "crescent/space_drag_policy.h"
#include "crescent/saved_profile_icon.h"
#include "crescent/space_operations.h"
#include "crescent/space_pager_policy.h"
#include "crescent/space_picture_policy.h"
#include "crescent/space_row_order_policy.h"
#include "crescent/space_row_shared_policy.h"
#include "crescent/sidebar_card_look.h"
#include "crescent/playing_notes.h"
#include "crescent/proposal_memo.h"
#include "crescent/row_card_policy.h"
#include "crescent/sidebar_refresh_policy.h"
#include "crescent/spaces_page_policy.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/spaces_snoozed_policy.h"
#include "crescent/sidebar_hover_cards.h"
#include "crescent/spaces_today_policy.h"
#include "base/uuid.h"
#include "crescent/tab_switcher_policy.h"
#include "crescent/tabs_left_tip_policy.h"
#include "crescent/user_file_save.h"
#include "crescent/window_pins_policy.h"
#include "crescent/themes.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#endif

namespace {

using crescent::CollapsedFolderKeeper;
using crescent::FolderMember;

void CollapsedFolders() {
  CollapsedFolderKeeper keeper;
  // Open folder: nothing kept.
  CHECK(keeper.Update("f", false, {{1, true, true}, {2, false, false}}).empty());
  // Collapsing keeps the active tab and the loaded one, not the saved pin.
  auto kept = keeper.Update("f", true, {{1, true, true}, {2, false, false}, {3, false, true}});
  CHECK(kept == (std::set<int32_t>{1, 3}));
  // Unloading a kept tab keeps it listed; selecting another one adds it.
  kept = keeper.Update("f", true, {{1, false, false}, {2, true, true}, {3, false, false}});
  CHECK(kept == (std::set<int32_t>{1, 2, 3}));
  // A tab moved out of the folder is no longer kept.
  kept = keeper.Update("f", true, {{1, false, false}, {2, false, false}});
  CHECK(kept == (std::set<int32_t>{1, 2}));
  // Opening the folder forgets the set; collapsing again starts over.
  CHECK(keeper.Update("f", false, {{1, false, false}, {2, false, false}}).empty());
  CHECK(keeper.Update("f", true, {{1, false, false}, {2, false, false}}).empty());
  // Nested: child C and parent P both collapsed; a tab of C is loaded and then
  // unloaded while P hides C. Every folder is updated on every pass, so C
  // still lists it after P opens.
  CollapsedFolderKeeper nested;
  nested.Update("P", true, {{7, false, false}});
  nested.Update("C", true, {{7, false, false}});
  nested.Update("P", true, {{7, false, true}});
  nested.Update("C", true, {{7, false, true}});
  nested.Update("P", true, {{7, false, false}});
  nested.Update("C", true, {{7, false, false}});
  CHECK(nested.Update("P", false, {{7, false, false}}).empty());
  CHECK(nested.Update("C", true, {{7, false, false}}) == (std::set<int32_t>{7}));
  // The same case through the sidebar's own pass: P > C, both collapsed, the
  // tab lives in C. UpdateKeptTabs visits C although P hides it.
  CollapsedFolderKeeper pass;
  const crescent::FolderTree tree = {{"", {{"P", true}}}, {"P", {{"C", true}}}};
  auto run = [&](bool loaded, bool p_collapsed) {
    crescent::FolderTree t = tree;
    t[""][0].collapsed = p_collapsed;
    return crescent::UpdateKeptTabs(pass, t, {{"C", {{7, false, loaded}}}}, 32);
  };
  run(false, true);
  run(true, true);
  auto after = run(false, true);
  CHECK(after["P"] == (std::set<int32_t>{7}));
  CHECK(after["C"] == (std::set<int32_t>{7}));
  after = run(false, false);
  CHECK(after["P"].empty());
  CHECK(after["C"] == (std::set<int32_t>{7}));
  // A depth limit stops the walk; folders below it are not visited.
  CollapsedFolderKeeper shallow;
  const auto limited = crescent::UpdateKeptTabs(shallow, tree, {{"C", {{7, true, true}}}}, 0);
  CHECK(limited.contains("P") && !limited.contains("C"));
  CHECK(limited.at("P").empty());
  // Deleted folders are dropped.
  keeper.Update("g", true, {{9, true, true}});
  CHECK_EQ(keeper.TrackedFolders(), 2u);
  keeper.Retain({"g"});
  CHECK_EQ(keeper.TrackedFolders(), 1u);
  std::cout << "COLLAPSED_FOLDER_KEEPS_TABS_PASS\n";
}

void HoverIntent() {
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  using base::Milliseconds;
  CHECK_EQ(crescent::HoverShowDelay(false, std::nullopt, t0), Milliseconds(500));
  CHECK_EQ(crescent::HoverShowDelay(true, std::nullopt, t0), Milliseconds(120));
  CHECK_EQ(crescent::HoverShowDelay(false, t0 - Milliseconds(400), t0), Milliseconds(120));
  CHECK_EQ(crescent::HoverShowDelay(false, t0 - Milliseconds(1500), t0), Milliseconds(500));

  // A card below the tile: leaving downwards and to the right is aiming at it.
  const gfx::RectF card(0, 100, 360, 460);
  const gfx::PointF exit(40, 60);
  CHECK(crescent::InAimTriangle(exit, gfx::PointF(60, 80), card));
  CHECK(crescent::InAimTriangle(exit, gfx::PointF(40, 99), card));
  CHECK(!crescent::InAimTriangle(exit, gfx::PointF(40, 40), card));     // Upwards.
  CHECK(!crescent::InAimTriangle(exit, gfx::PointF(-30, 70), card));    // Away to the left.
  CHECK(crescent::InAimTriangle(gfx::PointF(400, 300), gfx::PointF(380, 300), card));  // Card to the left.

  crescent::HoverLeaveTracker aim;
  aim.Inside(exit);
  CHECK(!aim.Outside(gfx::PointF(50, 70), card, t0));
  CHECK(!aim.Outside(gfx::PointF(55, 80), card, t0 + Milliseconds(300)));
  CHECK(aim.Outside(gfx::PointF(60, 90), card, t0 + Milliseconds(350)));

  crescent::HoverLeaveTracker away;
  away.Inside(exit);
  CHECK(!away.Outside(gfx::PointF(40, 40), card, t0));
  CHECK(away.Outside(gfx::PointF(40, 30), card, t0 + Milliseconds(150)));

  // Aiming first, then veering off, closes 150 ms after veering.
  crescent::HoverLeaveTracker veer;
  veer.Inside(exit);
  CHECK(!veer.Outside(gfx::PointF(50, 70), card, t0));
  CHECK(!veer.Outside(gfx::PointF(40, 20), card, t0 + Milliseconds(100)));
  CHECK(veer.Outside(gfx::PointF(40, 10), card, t0 + Milliseconds(250)));

  // Coming back inside resets the timer.
  veer.Inside(exit);
  CHECK(!veer.Outside(gfx::PointF(40, 30), card, t0 + Milliseconds(400)));

  // Beside a Favorite a slow pointer is waited for while it comes nearer, and no longer once it rests or turns away.
  crescent::HoverLeaveTracker slow(crescent::FavoriteHoverTiming());
  slow.Inside(exit);
  for (int i = 0; i < 10; ++i) CHECK(!slow.Outside(gfx::PointF(42 + 2 * i, 62 + 3 * i), card, t0 + Milliseconds(300 * i)));
  CHECK(!slow.Outside(gfx::PointF(60, 89), card, t0 + Milliseconds(3000)));
  CHECK(slow.Outside(gfx::PointF(60, 89), card, t0 + Milliseconds(3050)));
  slow.Inside(exit);
  CHECK(!slow.Outside(gfx::PointF(50, 70), card, t0));
  CHECK(!slow.Outside(gfx::PointF(40, 30), card, t0 + Milliseconds(100)));
  CHECK(slow.Outside(gfx::PointF(40, 30), card, t0 + Milliseconds(250)));

  // A folder's preview waits a full second, warm or not, and never opens under a menu or a drag.
  const crescent::HoverIntentTiming folder = crescent::FolderPreviewHoverTiming();
  CHECK_EQ(crescent::HoverShowDelay(false, std::nullopt, t0, folder), Milliseconds(1000));
  CHECK_EQ(crescent::HoverShowDelay(true, std::nullopt, t0, folder), Milliseconds(1000));
  CHECK_EQ(crescent::HoverShowDelay(false, t0 - Milliseconds(400), t0, folder), Milliseconds(1000));
  CHECK_EQ(folder.aim, Milliseconds(350));  // closing is unchanged
  CHECK(crescent::FolderPreviewMayOpen(true, false, false));
  CHECK(!crescent::FolderPreviewMayOpen(false, false, false));
  CHECK(!crescent::FolderPreviewMayOpen(true, true, false));
  CHECK(!crescent::FolderPreviewMayOpen(true, false, true));
  // The Space title row shows "⋯" and its highlight on the pointer, the keyboard or an open menu, and not otherwise.
  CHECK(!crescent::SpaceTitleRowActive(false, false, false));
  CHECK(crescent::SpaceTitleRowActive(true, false, false));
  CHECK(crescent::SpaceTitleRowActive(false, true, false));
  CHECK(crescent::SpaceTitleRowActive(false, false, true));
  std::cout << "SPACE_TITLE_ROW_PASS\n";
  std::cout << "HOVER_INTENT_PASS\n";
}

void AccessibilityTheme() {
  using namespace crescent;
  for (Theme theme : kAllThemes) {
    ThemeSettings settings;
    settings.theme = theme;
    settings.chosen_grain = 40;
    settings.chosen_texture = SidebarTexture::kFacets;
    const ThemeTokens base = ResolveTheme(settings, true);
    CHECK(AdjustThemeForAccessibility(base, false, false) == base);
    const ThemeTokens opaque = AdjustThemeForAccessibility(base, true, false);
    CHECK_EQ(opaque.grain_alpha, 0);
    CHECK_EQ(themecolor::A(opaque.glow), 0u);
    CHECK(opaque.texture == SidebarTexture::kSmooth);
    CHECK(opaque.sidebar_fill == SidebarFill::kGradient);
    for (PrismColor color : {opaque.tab_selected, opaque.tab_hover, opaque.panel, opaque.panel_selected})
      CHECK_EQ(themecolor::A(color), 0xFFu);
    const ThemeTokens contrast = AdjustThemeForAccessibility(base, false, true);
    CHECK_EQ(contrast.text_dim, contrast.text);
    CHECK_EQ(contrast.tab_text, contrast.text);
    CHECK_EQ(contrast.page_bar_dim, contrast.page_bar_text);
    CHECK(themecolor::A(contrast.page_bar_line) > 0 && base.page_bar_line == 0);
    const PrismColor selected = OpaqueOver(base.sidebar_top | 0xFF000000u, contrast.tab_selected);
    CHECK_GE(themecolor::Contrast(selected, contrast.tab_selected_text),
             themecolor::Contrast(selected, base.tab_selected_text) - 0.01);
  }
  std::cout << "ACCESSIBILITY_THEME_PASS\n";
}

void FloatingSidebar() {
  using crescent::FloatingSidebarInput;
  using crescent::FloatingSidebarStep;
  using crescent::NextFloatingSidebarStep;
  const crescent::FloatingSidebarMetrics m;
  // The page sits below a 40 DIP toolbar in a 1000 x 700 window.
  const gfx::Rect page(0, 40, 1000, 660);

  // The card keeps the docked width, inset 7 from the page's leading and bottom
  // edges and with no gap to the bar above it; it slides in from just off the
  // leading edge and is clamped to a narrow page.
  const gfx::Rect card = crescent::FloatingSidebarBounds(page, 260, 1.0);
  CHECK(card == gfx::Rect(7, 40, 260, 653));
  CHECK_EQ(card.y(), page.y());
  const gfx::Rect off = crescent::FloatingSidebarBounds(page, 260, 0.0);
  CHECK_EQ(off.right(), page.x());
  CHECK_EQ(off.y(), card.y());
  const gfx::Rect half = crescent::FloatingSidebarBounds(page, 260, 0.5);
  CHECK(half.x() > off.x() && half.x() < card.x());
  CHECK_EQ(crescent::FloatingSidebarBounds(gfx::Rect(0, 0, 200, 300), 260, 1.0).width(), 186);
  CHECK(crescent::FloatingSidebarBounds(gfx::Rect(), 260, 1.0).IsEmpty());

  // The reveal strip: 14 DIP along the page's leading edge, not the toolbar.
  CHECK(crescent::InFloatingSidebarEdge({0, 300}, page));
  CHECK(crescent::InFloatingSidebarEdge({13, 300}, page));
  CHECK(!crescent::InFloatingSidebarEdge({14, 300}, page));
  CHECK(!crescent::InFloatingSidebarEdge({5, 20}, page));
  CHECK(!crescent::InFloatingSidebarEdge({5, 700}, page));
  // A sidebar on the right edge: everything mirrors. The card sits inset 7 from the page's right edge and slides in
  // from just past it; the reveal strip is the page's right 14.
  crescent::FloatingSidebarMetrics right;
  right.on_right = true;
  const gfx::Rect right_card = crescent::FloatingSidebarBounds(page, 260, 1.0, right);
  CHECK(right_card.width() == 260 && right_card.y() == card.y() && right_card.height() == card.height());
  CHECK_EQ(right_card.right(), page.right() - 7);
  const gfx::Rect right_off = crescent::FloatingSidebarBounds(page, 260, 0.0, right);
  CHECK_EQ(right_off.x(), page.right());
  const gfx::Rect right_half = crescent::FloatingSidebarBounds(page, 260, 0.5, right);
  CHECK(right_half.x() < right_off.x() && right_half.x() > right_card.x());
  CHECK_EQ(crescent::FloatingSidebarBounds(gfx::Rect(0, 0, 200, 300), 260, 1.0, right).right(), 193);   // 200 less the inset, narrow page
  CHECK(crescent::InFloatingSidebarEdge({page.right() - 1, 300}, page, right));
  CHECK(crescent::InFloatingSidebarEdge({page.right() - 14, 300}, page, right));
  CHECK(!crescent::InFloatingSidebarEdge({page.right() - 15, 300}, page, right));
  CHECK(!crescent::InFloatingSidebarEdge({page.x(), 300}, page, right));   // the left edge no longer reveals it
  CHECK(!crescent::InFloatingSidebarEdge({page.right() - 5, 20}, page, right));
  CHECK(!crescent::InFloatingSidebarEdge({page.right() - 3, 300}, page));   // and the right edge doesn't, for a left sidebar
  // With page bars, the strip takes in the window's margin beyond the page, down to the window's bottom, on the
  // sidebar's side only, and still not beside the bars (where `page` starts).
  const gfx::Rect framed(8, 52, 984, 640);
  const gfx::Rect window(0, 0, 1000, 700);
  CHECK(crescent::InFloatingSidebarEdge({0, 300}, framed, {}, window));
  CHECK(crescent::InFloatingSidebarEdge({7, 699}, framed, {}, window));
  CHECK(!crescent::InFloatingSidebarEdge({2, 51}, framed, {}, window));   // Beside the bars.
  CHECK(!crescent::InFloatingSidebarEdge({22, 300}, framed, {}, window));
  CHECK(!crescent::InFloatingSidebarEdge({999, 300}, framed, {}, window));  // The other side.
  CHECK(crescent::InFloatingSidebarEdge({999, 300}, framed, right, window));
  CHECK(crescent::InFloatingSidebarEdge({978, 699}, framed, right, window));
  CHECK(!crescent::InFloatingSidebarEdge({977, 300}, framed, right, window));
  CHECK(!crescent::InFloatingSidebarEdge({0, 300}, framed, right, window));
  // A side panel is wider than a margin: neither it nor the edge beyond it reveals.
  CHECK(!crescent::InFloatingSidebarEdge({2, 300}, gfx::Rect(320, 52, 672, 640), {}, window));
  CHECK(crescent::InFloatingSidebarEdge({325, 300}, gfx::Rect(320, 52, 672, 640), {}, window));

  CHECK(!crescent::InFloatingSidebarEdge({5, 300}, gfx::Rect()));
  // A side panel before the page: its edge reveals, the panel doesn't.
  const gfx::Rect beside_panel(320, 40, 680, 660);
  CHECK(crescent::InFloatingSidebarEdge({320, 300}, beside_panel));
  CHECK(!crescent::InFloatingSidebarEdge({200, 300}, beside_panel));
  CHECK(crescent::FloatingSidebarBounds(beside_panel, 260, 1.0).x() == 327);

  // Resting on the edge reveals; crossing it doesn't.
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(10);
  crescent::FloatingSidebarEdgeRest rest;
  CHECK(!rest.Sample({2, 300}, t0));
  CHECK(rest.active());
  CHECK(!rest.Sample({2, 300}, t0 + base::Milliseconds(20)));
  CHECK(!rest.Sample({2, 300}, t0 + base::Milliseconds(40)));  // Too soon.
  CHECK(rest.Sample({2, 301}, t0 + base::Milliseconds(60)));
  rest.Reset();
  CHECK(!rest.active());
  // Sliding in to the screen's edge: 13 DIP in 51 ms is still moving; once
  // it has stopped there long enough, it rests.
  CHECK(!rest.Sample({13, 300}, t0));
  CHECK(!rest.Sample({6, 300}, t0 + base::Milliseconds(20)));
  CHECK(!rest.Sample({0, 300}, t0 + base::Milliseconds(51)));
  CHECK(rest.Sample({0, 300}, t0 + base::Milliseconds(60)));
  rest.Reset();
  CHECK(!rest.Sample({0, 300}, t0));
  CHECK(!rest.Sample({0, 300}, t0 + base::Milliseconds(80)));  // Two samples only.
  CHECK(rest.Sample({0, 300}, t0 + base::Milliseconds(90)));

  FloatingSidebarInput in;
  in.hidden = true;
  in.window_active = true;
  in.pointer_in_window = true;
  in.page = page;
  in.card = card;
  in.pointer = {3, 300};
  // Hidden: the edge is watched only in the focused window, with no menu or
  // address suggestions open.
  CHECK(NextFloatingSidebarStep(in) == FloatingSidebarStep::kWatchEdge);
  for (bool FloatingSidebarInput::*blocker :
       {&FloatingSidebarInput::menu_open, &FloatingSidebarInput::address_popup}) {
    FloatingSidebarInput blocked = in;
    blocked.*blocker = true;
    CHECK(NextFloatingSidebarStep(blocked) == FloatingSidebarStep::kNone);
  }
  for (bool FloatingSidebarInput::*needed :
       {&FloatingSidebarInput::window_active, &FloatingSidebarInput::pointer_in_window,
        &FloatingSidebarInput::hidden, &FloatingSidebarInput::enabled}) {
    FloatingSidebarInput off_input = in;
    off_input.*needed = false;
    CHECK(NextFloatingSidebarStep(off_input) == FloatingSidebarStep::kNone);
  }
  in.pointer = {400, 300};
  CHECK(NextFloatingSidebarStep(in) == FloatingSidebarStep::kNone);

  // The download count in the corner is not the edge: resting on it shows its
  // own list, and the rest of the edge still reveals. A card already shown
  // stays when the pointer is on it.
  {
    FloatingSidebarInput corner = in;
    corner.corner = gfx::Rect(0, 640, 70, 40);
    corner.pointer = {5, 660};
    CHECK(NextFloatingSidebarStep(corner) == FloatingSidebarStep::kNone);
    corner.pointer = {5, 639};
    CHECK(NextFloatingSidebarStep(corner) == FloatingSidebarStep::kWatchEdge);
    corner.shown = true;
    corner.pointer = {5, 660};
    corner.card = gfx::Rect(0, 40, 260, 660);
    CHECK(NextFloatingSidebarStep(corner) == FloatingSidebarStep::kStay);
  }

  // Shown: it stays on the card and within 30 DIP of it.
  in.shown = true;
  for (gfx::Point inside : {gfx::Point(100, 300), gfx::Point(card.right() + 29, 300),
                            gfx::Point(100, card.y() - 29), gfx::Point(100, card.bottom() + 29)}) {
    in.pointer = inside;
    CHECK(NextFloatingSidebarStep(in) == FloatingSidebarStep::kStay);
  }
  // Further out, or out of the window, it retreats after the delay.
  in.pointer = {card.right() + 31, 300};
  CHECK(NextFloatingSidebarStep(in) == FloatingSidebarStep::kRetreatSoon);
  CHECK_EQ(m.retreat_delay, base::Milliseconds(300));
  in.pointer = {100, 300};
  in.pointer_in_window = false;
  CHECK(NextFloatingSidebarStep(in) == FloatingSidebarStep::kRetreatSoon);
  // In use (its menu, a drag, a resize, a text field, a popup under the
  // pointer, or any menu) it stays wherever the pointer is, even when the
  // window loses focus to that popup.
  in.pointer = {900, 300};
  in.pointer_in_window = true;
  for (bool FloatingSidebarInput::*hold :
       {&FloatingSidebarInput::held, &FloatingSidebarInput::menu_open}) {
    FloatingSidebarInput held = in;
    held.*hold = true;
    held.window_active = false;
    CHECK(NextFloatingSidebarStep(held) == FloatingSidebarStep::kStay);
  }
  // It goes at once when the window loses focus, the address suggestions
  // open, the setting is turned off or the sidebar is docked.
  in.pointer = {100, 300};
  for (bool FloatingSidebarInput::*now : {&FloatingSidebarInput::window_active, &FloatingSidebarInput::hidden,
                                          &FloatingSidebarInput::enabled}) {
    FloatingSidebarInput gone = in;
    gone.*now = false;
    CHECK(NextFloatingSidebarStep(gone) == FloatingSidebarStep::kRetreatNow);
  }
  FloatingSidebarInput typing = in;
  typing.address_popup = true;
  typing.held = true;
  CHECK(NextFloatingSidebarStep(typing) == FloatingSidebarStep::kRetreatNow);

  // A click on the page beside the card sends it away; on the card it doesn't.
  CHECK(crescent::FloatingSidebarClickRetreats(true, {card.right() + 10, 300}, card, page));
  CHECK(!crescent::FloatingSidebarClickRetreats(true, {100, 300}, card, page));
  CHECK(!crescent::FloatingSidebarClickRetreats(false, {600, 300}, card, page));
  CHECK(!crescent::FloatingSidebarClickRetreats(true, {600, 20}, card, page));  // The toolbar.
  std::cout << "FLOATING_SIDEBAR_PASS\n";
}

void SidebarOutline() {
  using crescent::OrderOutlineList;
  using crescent::OutlineItem;
  using crescent::OutlinePlacement;
  const std::vector<std::string> pins{"a", "b", "c"};
  auto names = [&](const std::vector<OutlineItem>& items, const std::vector<std::string>& folders) {
    std::string out;
    for (const auto& item : items) out += item.folder ? folders[item.index] : pins[item.index];
    return out;
  };
  // Older folders (no place): first in a Space, after the pins in a folder.
  CHECK_EQ(names(OrderOutlineList(pins, {{}, {}}, true), {"F", "G"}), "FGabc");
  CHECK_EQ(names(OrderOutlineList(pins, {{}, {}}, false), {"F", "G"}), "abcFG");
  // Before a pin, after every pin (""), and in record order at one place.
  OutlinePlacement before_b{.before_pin = "b"};
  OutlinePlacement at_end{.before_pin = ""};
  CHECK_EQ(names(OrderOutlineList(pins, {before_b, at_end, before_b}, true), {"F", "G", "H"}), "aFHbcG");
  // The pin it sits before is missing (not restored yet, unpinned, moved):
  // the slot keeps it near its old place; without one, the default.
  OutlinePlacement gone{.before_pin = "x", .slot = 2};
  CHECK_EQ(names(OrderOutlineList(pins, {gone}, true), {"F"}), "abFc");
  OutlinePlacement gone_far{.before_pin = "x", .slot = 9};
  CHECK_EQ(names(OrderOutlineList(pins, {gone_far}, true), {"F"}), "abcF");
  CHECK_EQ(names(OrderOutlineList(pins, {{.before_pin = "x"}}, true), {"F"}), "Fabc");
  // The pin it sits before only sleeps (it is not drawn): before the next one that is, or after them all, also when a pin is added above it; one that is missing keeps the slot.
  const auto drawn = [](std::vector<std::string> all, const std::set<std::string>& asleep, OutlinePlacement folder) {
    std::vector<std::string> shown = all;
    std::erase_if(shown, [&](const std::string& pin) { return asleep.contains(pin); });
    std::vector<OutlinePlacement> folders{folder};
    crescent::AnchorToShownPins(folders, all, shown);
    std::string out;
    for (const auto& item : OrderOutlineList(shown, folders, true)) out += item.folder ? "F" : shown[item.index];
    return out;
  };
  OutlinePlacement before_x{.before_pin = "x", .slot = 3};
  CHECK_EQ(drawn({"a", "b", "c", "x"}, {"x"}, before_x), "abcF");
  CHECK_EQ(drawn({"a", "A", "b", "c", "x"}, {"x"}, before_x), "aAbcF");
  CHECK_EQ(drawn({"a", "A", "b", "c", "x", "y", "d"}, {"x", "y"}, before_x), "aAbcFd");
  CHECK_EQ(drawn({"a", "A", "b", "c", "x", "d"}, {}, before_x), "aAbcFxd");
  CHECK_EQ(drawn({"x", "a", "b"}, {"x"}, before_x), "Fab");
  CHECK_EQ(drawn({"a", "A", "b", "c"}, {}, before_x), "aAbFc");
  CHECK_EQ(drawn({"a", "x", "b"}, {"x"}, at_end), "abF");
  CHECK_EQ(drawn({"x"}, {"x"}, before_x), "F");
  // The pin moved (dragged to the top): the folder goes with it.
  const std::vector<std::string> moved{"b", "a", "c"};
  CHECK(OrderOutlineList(moved, {before_b}, true) ==
        (std::vector<OutlineItem>{{true, 0}, {false, 0}, {false, 1}, {false, 2}}));
  // No pins at all: every folder, in record order.
  CHECK(OrderOutlineList({}, {before_b, at_end, {}}, true) ==
        (std::vector<OutlineItem>{{true, 0}, {true, 1}, {true, 2}}));

  // An imported list keeps its order: each folder sits before the next pin.
  const auto placements = crescent::PlacementsForOrder(
      {{"a", false}, {"F", true}, {"G", true}, {"b", false}, {"H", true}});
  CHECK(placements.at("F") == (OutlinePlacement{.before_pin = "b", .slot = 1}));
  CHECK(placements.at("G") == (OutlinePlacement{.before_pin = "b", .slot = 1}));
  CHECK(placements.at("H") == (OutlinePlacement{.before_pin = "", .slot = 2}));
  CHECK_EQ(names(OrderOutlineList({"a", "b"}, {placements.at("F"), placements.at("G"), placements.at("H")}, true),
                 {"F", "G", "H"}),
           "aFGbH");

  // Stored in the folder record; malformed fields are refused.
  base::DictValue record;
  crescent::WriteOutlinePlacement(record, {.before_pin = "b", .slot = 1});
  CHECK(crescent::IsValidOutlinePlacement(record));
  CHECK(crescent::ReadOutlinePlacement(record) == (OutlinePlacement{.before_pin = "b", .slot = 1}));
  crescent::WriteOutlinePlacement(record, {});
  CHECK(!record.contains(crescent::kFolderBeforePinKey) && !record.contains(crescent::kFolderSlotKey));
  record.Set(crescent::kFolderSlotKey, -1);
  CHECK(!crescent::IsValidOutlinePlacement(record));
  record.Set(crescent::kFolderSlotKey, "2");
  CHECK(!crescent::IsValidOutlinePlacement(record));
  record.Remove(crescent::kFolderSlotKey);
  record.Set(crescent::kFolderBeforePinKey, std::string(crescent::kMaxFolderAnchorLength + 1, 'a'));
  CHECK(!crescent::IsValidOutlinePlacement(record));
  record.Set(crescent::kFolderBeforePinKey, 7);
  CHECK(!crescent::IsValidOutlinePlacement(record));
  std::cout << "SIDEBAR_OUTLINE_ORDER_PASS\n";
}

void VisibleBand() {
  using crescent::ShouldBuildFolder;
  using crescent::VisibleBand;
  // A 400 DIP view scrolled to 1000: quarter-screen steps of 100.
  const VisibleBand band{1030, 400};
  const auto q = crescent::QuantizeVisibleBand(band);
  CHECK_EQ(q.top, 1000);
  CHECK_EQ(q.height, 500);  // 1000..1500 covers 1030..1430.
  CHECK_EQ(crescent::QuantizeVisibleBand({0, 0}).height, 0);
  // Built: kept within two screens of the band, released beyond.
  CHECK(ShouldBuildFolder(true, 1100, 1200, band, false));    // In view.
  CHECK(ShouldBuildFolder(true, 2000, 2100, band, false));    // 1.25 screens below.
  CHECK(ShouldBuildFolder(true, 260, 300, band, false));      // 1.75 screens above.
  CHECK(!ShouldBuildFolder(true, 2400, 2500, band, false));   // Beyond 1500 + 800.
  CHECK(!ShouldBuildFolder(true, 0, 150, band, false));       // Beyond 1000 - 800.
  // Released: built again only within one screen.
  CHECK(ShouldBuildFolder(false, 1800, 1850, band, false));   // 0.75 screens below.
  CHECK(!ShouldBuildFolder(false, 2000, 2100, band, false));  // The hysteresis gap.
  CHECK(ShouldBuildFolder(false, 550, 650, band, false));
  CHECK(!ShouldBuildFolder(false, 300, 550, band, false));
  // In use, a built folder stays; a released one isn't built for it.
  CHECK(ShouldBuildFolder(true, 5000, 5100, band, true));
  CHECK(!ShouldBuildFolder(false, 5000, 5100, band, true));
  // No visible area known yet: everything is built.
  CHECK(ShouldBuildFolder(false, 5000, 5100, {}, false));
  // A small scroll within one step changes nothing.
  for (int top : {1000, 1030, 1099})
    CHECK(!ShouldBuildFolder(true, 2401, 2500, {top, 400}, false));
  std::cout << "SIDEBAR_VISIBLE_BAND_PASS\n";
}

void SpaceSlide() {
  using crescent::ShouldSlideSpace;
  using crescent::SpaceIconDirection;
  using crescent::SpaceSlideStart;
  CHECK_EQ(SpaceIconDirection(0, 3, 4), 1);
  CHECK_EQ(SpaceIconDirection(3, 1, 4), -1);
  CHECK_EQ(SpaceIconDirection(1, 1, 4), 0);
  CHECK_EQ(SpaceIconDirection(0, 0, 1), 0);
  CHECK_EQ(SpaceIconDirection(-1, 1, 2), 0);
  CHECK_EQ(SpaceIconDirection(1, -1, 2), 0);
  CHECK_EQ(SpaceIconDirection(2, 0, 2), 0);
  CHECK_EQ(SpaceIconDirection(0, 2, 2), 0);
  CHECK(ShouldSlideSpace(-1, false, true));
  CHECK(ShouldSlideSpace(1, false, true));
  CHECK(!ShouldSlideSpace(0, false, true));  // Other entry points supply no hint.
  CHECK(!ShouldSlideSpace(1, true, true));
  CHECK(!ShouldSlideSpace(1, false, false));
  CHECK_EQ(SpaceSlideStart(1, 280, std::nullopt), 280);
  CHECK_EQ(SpaceSlideStart(-1, 280, std::nullopt), -280);
  CHECK_EQ(SpaceSlideStart(1, 280, 72.5), 72.5);
  CHECK_EQ(SpaceSlideStart(1, 280, -72.5), 72.5);
  CHECK_EQ(SpaceSlideStart(-1, 280, 72.5), -72.5);
  CHECK_EQ(SpaceSlideStart(-1, 220, 250), -220);
  CHECK_EQ(SpaceSlideStart(-1, 280, 0), 0);
  std::shared_ptr<const crescent::SpaceIconSelection> pending;
  {
    std::shared_ptr<crescent::SpaceIconSelection> source;
    auto first = crescent::NewSpaceIconSelection(source);
    CHECK(!first->superseded);
    pending = crescent::NewSpaceIconSelection(source);
    CHECK(first->superseded);
    std::shared_ptr<crescent::SpaceIconSelection> other;
    auto independent = crescent::NewSpaceIconSelection(other);
    crescent::SupersedeSpaceIconSelection(other);  // An explicit handoff from the other sidebar.
    CHECK(independent->superseded);
    CHECK(!pending->superseded);
  }
  CHECK(!pending->superseded);  // The source window closed during the load.
  std::cout << "SPACE_SLIDE_PASS\n";
}

// A footer icon dragged to change the order of Spaces: four icons of one
// Profile, 28 wide and 4 apart, the first at x 40.
void SpaceDrag() {
  const std::vector<gfx::Rect> slots = {{40, 1, 28, 28}, {72, 1, 28, 28}, {104, 1, 28, 28}, {136, 1, 28, 28}};
  // It follows the pointer from where it was held, and stops at its Profile's ends.
  CHECK_EQ(crescent::SpaceDragLeft(slots, 90, 10), 80);
  CHECK_EQ(crescent::SpaceDragLeft(slots, 10, 10), 40);
  CHECK_EQ(crescent::SpaceDragLeft(slots, 900, 10), 136);
  // A right-to-left row lays its first icon on the right: the ends are the same two places.
  // (the production code mirrors the layout's rects with the same helper: a row 200 wide)
  std::vector<gfx::Rect> mirrored;
  for (const auto& logical : slots) mirrored.push_back(crescent::SpaceDragMirror(logical, 204, true));
  CHECK_EQ(mirrored[0].x(), 136);
  CHECK_EQ(mirrored[3].x(), 40);
  CHECK_EQ(crescent::SpaceDragMirror(slots[1], 204, false).x(), 72);
  CHECK_EQ(crescent::SpaceDragLeft(mirrored, 90, 10), 80);
  CHECK_EQ(crescent::SpaceDragLeft(mirrored, 10, 10), 40);
  CHECK_EQ(crescent::SpaceDragLeft(mirrored, 900, 10), 136);
  CHECK_EQ(crescent::SpaceDragPlace(mirrored, 136), 0u);
  CHECK_EQ(crescent::SpaceDragPlace(mirrored, 41), 3u);
  // Any icon of a whole row of five one-Space Profiles can go to either end.
  const std::vector<gfx::Rect> row5 = {{40, 1, 28, 28}, {72, 1, 28, 28}, {104, 1, 28, 28}, {136, 1, 28, 28}, {168, 1, 28, 28}};
  CHECK_EQ(crescent::SpaceDragPlace(row5, crescent::SpaceDragLeft(row5, 0, 14)), 0u);
  CHECK_EQ(crescent::SpaceDragPlace(row5, crescent::SpaceDragLeft(row5, 999, 14)), 4u);
  // It takes the nearest place; half way keeps the earlier one.
  CHECK_EQ(crescent::SpaceDragPlace(slots, 40), 0u);
  CHECK_EQ(crescent::SpaceDragPlace(slots, 56), 0u);
  CHECK_EQ(crescent::SpaceDragPlace(slots, 57), 1u);
  CHECK_EQ(crescent::SpaceDragPlace(slots, 104), 2u);
  CHECK_EQ(crescent::SpaceDragPlace(slots, 136), 3u);
  // The others make room, whichever way it goes; every place is taken once.
  const auto shown = [](size_t from, size_t to) {
    std::string order(4, '?');
    const std::string names = "ABCD";
    for (size_t i = 0; i < 4; ++i) order[crescent::SpaceSlotWhileDragged(i, from, to)] = names[i];
    return order;
  };
  CHECK_EQ(shown(2, 0), "CABD");
  CHECK_EQ(shown(0, 3), "BCDA");
  CHECK_EQ(shown(1, 2), "ACBD");
  CHECK_EQ(shown(3, 1), "ADBC");
  CHECK_EQ(shown(1, 1), "ABCD");
  // Only a release on the row drops: one point beyond any edge keeps the order as
  // it was, one point inside saves the new one. The row covers x 100 to 239 and
  // y 500 to 529.
  const gfx::Rect row(100, 500, 140, 30);
  const auto released = [&](int x, int y) { return shown(2, crescent::SpaceDragInRow(row, gfx::Point(x, y)) ? 0 : 2); };
  CHECK_EQ(released(170, 515), "CABD");
  CHECK_EQ(released(100, 515), "CABD");
  CHECK_EQ(released(239, 515), "CABD");
  CHECK_EQ(released(170, 500), "CABD");
  CHECK_EQ(released(170, 529), "CABD");
  CHECK_EQ(released(99, 515), "ABCD");
  CHECK_EQ(released(240, 515), "ABCD");
  CHECK_EQ(released(170, 499), "ABCD");
  CHECK_EQ(released(170, 530), "ABCD");
  // What counts is what shows of the row. Sliding in, the floating sidebar hangs
  // past the window's edge: the row still reaches x 100, but shows from x 140
  // only. A release in the part cut away calls the drag off, and the row scrolls
  // from the edge that shows.
  const gfx::Rect shows(140, 500, 100, 30);
  CHECK(row.Contains(gfx::Point(139, 515)));
  CHECK(!crescent::SpaceDragInRow(shows, gfx::Point(139, 515)));
  CHECK(!crescent::SpaceDragInRow(shows, gfx::Point(100, 515)));
  CHECK(crescent::SpaceDragInRow(shows, gfx::Point(140, 515)));
  CHECK_EQ(crescent::SpaceDragScrollStep(shows, 140), -7);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 140), 0);
  // Near either end the row scrolls towards it, more the nearer.
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 170), 0);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 124), 0);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 216), 0);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 123), -1);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 217), 1);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 100), -7);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 240), 7);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 95), -7);
  CHECK_EQ(crescent::SpaceDragScrollStep(row, 245), 7);
  // A tick never scrolls past either end. A row that fits (its content no wider
  // than what shows) does not move at all.
  CHECK_EQ(crescent::SpaceDragScrollTarget(0, -7, 140, 140), 0);
  CHECK_EQ(crescent::SpaceDragScrollTarget(0, 7, 140, 140), 0);
  CHECK_EQ(crescent::SpaceDragScrollTarget(0, 7, 100, 140), 0);
  CHECK_EQ(crescent::SpaceDragScrollTarget(0, -7, 100, 140), 0);
  // 300 of content in 140: it runs from 0 to 160 and stops exactly there.
  CHECK_EQ(crescent::SpaceDragScrollTarget(50, 7, 300, 140), 57);
  CHECK_EQ(crescent::SpaceDragScrollTarget(50, -7, 300, 140), 43);
  CHECK_EQ(crescent::SpaceDragScrollTarget(3, -7, 300, 140), 0);
  CHECK_EQ(crescent::SpaceDragScrollTarget(0, -7, 300, 140), 0);
  CHECK_EQ(crescent::SpaceDragScrollTarget(157, 7, 300, 140), 160);
  CHECK_EQ(crescent::SpaceDragScrollTarget(160, 7, 300, 140), 160);
  std::cout << "SPACE_ICON_DRAG_PASS\n";
}

// The footer of a Space's card on the Spaces page: when its handle works, where an arrow key moves a card, which places of the whole row a move of
// cards is (the board lists only some of the row's icons), and where the "⋯" menu anchors.
void SpaceCardFooter() {
  using crescent::SpaceCardHandleEnabled;
  using crescent::SpaceCardKeyTarget;
  using crescent::SpaceCardMoveFacts;
  using crescent::SpaceCardRowIndices;
  using crescent::SpaceRowItem;
  // The handle works with two cards or more, a row that can be saved, a window that can save it, and a Space that is not on its way to another Profile.
  const SpaceCardMoveFacts ok{.cards = 3, .order_writable = true, .window_can_save = true, .moving = false};
  CHECK(SpaceCardHandleEnabled(ok));
  CHECK(SpaceCardHandleEnabled({.cards = 2, .order_writable = true, .window_can_save = true}));
  CHECK(!SpaceCardHandleEnabled({.cards = 1, .order_writable = true, .window_can_save = true}));  // nowhere to go
  CHECK(!SpaceCardHandleEnabled({.cards = 0, .order_writable = true, .window_can_save = true}));
  CHECK(!SpaceCardHandleEnabled({.cards = 3, .order_writable = false, .window_can_save = true}));  // Local State read-only or managed
  CHECK(!SpaceCardHandleEnabled({.cards = 3, .order_writable = true, .window_can_save = false}));  // a private window saves nothing
  CHECK(!SpaceCardHandleEnabled({.cards = 3, .order_writable = true, .window_can_save = true, .moving = true}));
  // Arrow keys move a card one place, as the board shows it: Right goes right, and in a right-to-left board that is toward the first card.
  CHECK(SpaceCardKeyTarget(1, 3, /*right_arrow=*/true, /*rtl=*/false) == std::optional<size_t>(2));
  CHECK(SpaceCardKeyTarget(1, 3, /*right_arrow=*/false, /*rtl=*/false) == std::optional<size_t>(0));
  CHECK(SpaceCardKeyTarget(1, 3, /*right_arrow=*/true, /*rtl=*/true) == std::optional<size_t>(0));
  CHECK(SpaceCardKeyTarget(1, 3, /*right_arrow=*/false, /*rtl=*/true) == std::optional<size_t>(2));
  // At either end nothing moves; a place the board does not have is none.
  CHECK(!SpaceCardKeyTarget(2, 3, true, false));
  CHECK(!SpaceCardKeyTarget(0, 3, false, false));
  CHECK(!SpaceCardKeyTarget(0, 3, true, true));
  CHECK(!SpaceCardKeyTarget(2, 3, false, true));
  CHECK(!SpaceCardKeyTarget(3, 3, true, false));
  CHECK(!SpaceCardKeyTarget(0, 0, true, false));
  CHECK(SpaceCardKeyTarget(0, 2, true, false) == std::optional<size_t>(1));
  // The row the Space bar shows: A1 A2, an unloaded Profile B (one icon, no card), C1, an unloaded D, C2. The board lists A1 A2 C1 C2.
  const std::vector<SpaceRowItem> row = {{"A", "a1"}, {"A", "a2"}, {"B", ""}, {"C", "c1"}, {"D", ""}, {"C", "c2"}};
  const std::vector<SpaceRowItem> cards = {{"A", "a1"}, {"A", "a2"}, {"C", "c1"}, {"C", "c2"}};
  // Card 0 to card 2's place takes the row's place of C1 (3); card 3 to card 0's takes A1's (0).
  const auto first = SpaceCardRowIndices(row, cards, 0, 2);
  CHECK(first && first->from == 0u && first->to == 3u);
  const auto last = SpaceCardRowIndices(row, cards, 3, 0);
  CHECK(last && last->from == 5u && last->to == 0u);
  // The row after those moves holds the cards in the order the board shows: C1 passed A1, A2 and the unloaded B stands where it did relative to them.
  const auto moved = crescent::MoveInSpaceRow(row, first->from, first->to);
  CHECK((moved == std::vector<SpaceRowItem>{{"A", "a2"}, {"B", ""}, {"C", "c1"}, {"A", "a1"}, {"D", ""}, {"C", "c2"}}));
  const auto back = crescent::MoveInSpaceRow(row, last->from, last->to);
  CHECK((back == std::vector<SpaceRowItem>{{"C", "c2"}, {"A", "a1"}, {"A", "a2"}, {"B", ""}, {"C", "c1"}, {"D", ""}}));
  // A one-place move passes the next card, whatever hides between.
  const auto step = SpaceCardRowIndices(row, cards, 1, 2);
  CHECK(step && step->from == 1u && step->to == 3u);
  // A card that is not of the row (a stale board) or a place that is not there moves nothing.
  CHECK(!SpaceCardRowIndices(row, {{"A", "a1"}, {"X", "x"}}, 1, 0));
  CHECK(!SpaceCardRowIndices(row, cards, 0, 4));
  CHECK(!SpaceCardRowIndices(row, cards, 4, 0));
  CHECK(!SpaceCardRowIndices({}, cards, 0, 1));
  // The "⋯" menu opens above the button and back from it: the anchor reaches the display's bottom, so that the menu has no room below it.
  const gfx::Rect button(400, 640, 28, 28);
  CHECK(crescent::SpaceMenuAboveAnchor(button, 900) == gfx::Rect(400, 640, 28, 260));
  CHECK(crescent::SpaceMenuAboveAnchor(button, 668) == gfx::Rect(400, 640, 28, 28));  // already at the display's bottom
  CHECK(crescent::SpaceMenuAboveAnchor(button, 100) == button);                    // a display above it (no change)
  std::cout << "SPACE_CARD_FOOTER_PASS\n";
}

// A Space's card on the Spaces page: which rows show while folders are shut, and the Profile chip's short name (spaces_board_policy.h).
void SpacesBoardRows() {
  using crescent::BoardRowRef;
  using crescent::BoardRowsShown;
  // Work (folder) holds a pin and Docs (folder); Docs holds a pin; a loose pin; Misc (folder) holds a pin.
  const std::vector<BoardRowRef> rows = {{"work", "", true}, {"p1", "work", false}, {"docs", "work", true}, {"p2", "docs", false},
                                         {"p3", "", false}, {"misc", "", true}, {"p4", "misc", false}};
  // Every folder starts shut: only the top level shows.
  auto shown = BoardRowsShown(rows, {});
  CHECK((shown == std::vector<bool>{true, false, false, false, true, true, false}));
  // Work open: its pin and the folder Docs show (shut); Docs' pin does not.
  shown = BoardRowsShown(rows, {"work"});
  CHECK((shown == std::vector<bool>{true, true, true, false, true, true, false}));
  // Docs open under a shut Work: nothing of it shows (a row shows only when every folder above it is open).
  shown = BoardRowsShown(rows, {"docs"});
  CHECK((shown == std::vector<bool>{true, false, false, false, true, true, false}));
  shown = BoardRowsShown(rows, {"work", "docs", "misc"});
  CHECK(std::ranges::all_of(shown, [](bool row) { return row; }));
  CHECK(BoardRowsShown({}, {"work"}).empty());
  // A row whose folder is not listed (stale data) is as a top-level row of a shut folder: hidden until that folder is open.
  CHECK((BoardRowsShown({{"x", "gone", false}}, {}) == std::vector<bool>{false}));
  CHECK((BoardRowsShown({{"x", "gone", false}}, {"gone"}) == std::vector<bool>{true}));
  // A loop in malformed data ends: nothing shows.
  CHECK((BoardRowsShown({{"a", "b", true}, {"b", "a", true}, {"c", "a", false}}, {}) == std::vector<bool>{false, false, false}));
  // The chip's name: short names whole, long ones cut with an ellipsis, an empty one "Profile"; never half of a surrogate pair.
  CHECK(crescent::ShortProfileName(u"Work") == u"Work");
  CHECK(crescent::ShortProfileName(u"") == u"Profile");
  CHECK(crescent::ShortProfileName(u"Exactly 14 cha") == u"Exactly 14 cha");
  CHECK(crescent::ShortProfileName(u"A very long Profile name") == u"A very long Pr…");
  CHECK(crescent::ShortProfileName(u"abcdefghijklm\U0001F600tail", 14) == u"abcdefghijklm…");
  CHECK(crescent::ShortProfileName(u"abcdefghijkl\U0001F600tail", 14) == u"abcdefghijkl\U0001F600…");
  // A split view inside a folder (at any depth) is found; one outside it is not.
  const std::vector<BoardRowRef> with_split = {{"f", "", true, false}, {"g", "f", true, false}, {"s", "g", false, true}, {"p", "", false, false}, {"t", "", false, true}};
  CHECK(crescent::FolderHoldsSplitRow(with_split, "f"));
  CHECK(crescent::FolderHoldsSplitRow(with_split, "g"));
  CHECK(!crescent::FolderHoldsSplitRow(with_split, "p"));
  CHECK(!crescent::FolderHoldsSplitRow({{"f", "", true, false}, {"x", "f", false, false}, {"t", "", false, true}}, "f"));

  // Folders of a Space: "a" holds "b" and "c"; "b" holds "d"; "e" is another top-level folder of the same Space; "x" is in another.
  const std::string space = "11111111-1111-4111-8111-111111111111", other = "22222222-2222-4222-8222-222222222222";
  const auto id = [](char c) { return std::string(8, c) + "-" + std::string(4, c) + "-4" + std::string(3, c) + "-8" + std::string(3, c) + "-" + std::string(12, c); };
  const auto folder = [&](char c, char parent, const std::string& in, const std::string& name) {
    base::DictValue record;
    record.Set("id", id(c));
    record.Set("name", name);
    record.Set("space_id", in);
    record.Set("parent_id", parent ? id(parent) : std::string());
    record.Set("collapsed", c == 'c');
    record.Set("sort", "name_asc");
    return record;
  };
  base::DictValue data;
  data.Set("version", 1);
  base::ListValue records;
  for (auto& record : {folder('a', 0, space, "A"), folder('b', 'a', space, "B"), folder('c', 'a', space, "C"), folder('d', 'b', space, "D"), folder('e', 0, space, "E"), folder('f', 0, other, "F")})
    records.Append(record.Clone());
  data.Set("folders", std::move(records));
  CHECK((crescent::FolderSubtreeIds(data, id('a')) == std::vector<std::string>{id('a'), id('b'), id('c'), id('d')}));
  CHECK((crescent::FolderSubtreeIds(data, id('e')) == std::vector<std::string>{id('e')}));
  CHECK(crescent::FolderSubtreeIds(data, id('z')).empty());
  CHECK_EQ(crescent::FolderSubtreeHeight(data, id('a')), 2u);
  CHECK_EQ(crescent::FolderSubtreeHeight(data, id('b')), 1u);
  CHECK_EQ(crescent::FolderSubtreeHeight(data, id('e')), 0u);
  CHECK_EQ(crescent::FolderDepth(data, ""), 0u);
  CHECK_EQ(crescent::FolderDepth(data, id('a')), 1u);
  CHECK_EQ(crescent::FolderDepth(data, id('d')), 3u);
  // A folder fits under a list while its deepest folder stays within the limit.
  CHECK(crescent::FolderSubtreeFitsUnder(data, id('a'), id('e'), data));
  CHECK(crescent::FolderSubtreeFitsUnder(data, id('a'), "", data));
  CHECK(!crescent::FolderSubtreeFitsUnder(data, id('z'), "", data));
  {
    base::DictValue deep;
    deep.Set("version", 1);
    base::ListValue chain;
    std::string parent;
    std::string last;
    for (size_t i = 0; i < crescent::kMaxSidebarFolderDepth; ++i) {  // 32 nested folders: the last has 31 ancestors
      const std::string made = base::Uuid::GenerateRandomV4().AsLowercaseString();
      base::DictValue record;
      record.Set("id", made);
      record.Set("name", "n");
      record.Set("space_id", other);
      record.Set("parent_id", parent);
      chain.Append(std::move(record));
      parent = last = made;
    }
    deep.Set("folders", std::move(chain));
    CHECK_EQ(crescent::FolderDepth(deep, last), crescent::kMaxSidebarFolderDepth);
    CHECK(crescent::FolderSubtreeFitsUnder(data, id('e'), "", deep));   // a folder with nothing in it at the top level
    CHECK(crescent::FolderSubtreeFitsUnder(data, id('e'), last, deep));   // under the last of 32: it has 32 folders above it, the most that may
    CHECK(!crescent::FolderSubtreeFitsUnder(data, id('b'), last, deep));  // "b" with its "d": one level more than folders may nest
  }
  // The copy: new ids, the other Space, the root in the list it was dropped in with no place of its own, the rest as they were.
  int made = 0;
  const auto fresh = [&]() { return id(static_cast<char>('5' + made++)); };
  base::DictValue placed = data.Clone();
  for (auto& value : *placed.FindList("folders"))
    if (*value.GetDict().FindString("id") == id('a')) {
      value.GetDict().Set("before_pin", "pin-1");
      value.GetDict().Set("slot", 3);
    } else if (*value.GetDict().FindString("id") == id('b')) {
      value.GetDict().Set("before_pin", "pin-2");
    }
  const auto copy = crescent::CopyFolderSubtree(placed, id('a'), other, id('f'), fresh);
  CHECK(copy.has_value());
  CHECK_EQ(copy->records.size(), 4u);
  CHECK_EQ(copy->renamed.size(), 4u);
  CHECK(copy->root == copy->renamed.at(id('a')));
  for (const auto& [from, to] : copy->renamed) CHECK(from != to);
  const auto& root = copy->records[0].GetDict();
  CHECK(*root.FindString("id") == copy->root && *root.FindString("space_id") == other && *root.FindString("parent_id") == id('f') && *root.FindString("name") == "A");
  CHECK(!root.Find("before_pin") && !root.Find("slot"));  // the drop places it
  const auto& inner = copy->records[1].GetDict();  // "b"
  CHECK(*inner.FindString("parent_id") == copy->root && *inner.FindString("space_id") == other && *inner.FindString("before_pin") == "pin-2");
  const auto& grandchild = copy->records[3].GetDict();  // "d"
  CHECK(*grandchild.FindString("parent_id") == copy->renamed.at(id('b')));
  CHECK(*copy->records[2].GetDict().FindString("sort") == "name_asc" && copy->records[2].GetDict().FindBool("collapsed") == true);  // "c": its look kept
  {
    // Pins made again under other identities: the folders that name them name the new ones (a live folder would make every item of its feed once more).
    base::DictValue record = copy->records[1].GetDict().Clone();
    record.Set("live_items", base::ListValue().Append(base::DictValue().Set("id", "pin-3").Set("url", "https://feed.test/1")).Append("pin-4").Append(base::DictValue().Set("id", "gone").Set("url", "https://feed.test/2")));
    crescent::RenamePinsInFolderRecord(record, {{"pin-2", "new-2"}, {"pin-3", "new-3"}, {"pin-4", "new-4"}});
    CHECK_EQ(*record.FindString("before_pin"), "new-2");
    const base::ListValue& items = *record.FindList("live_items");
    CHECK(*items[0].GetDict().FindString("id") == "new-3" && *items[0].GetDict().FindString("url") == "https://feed.test/1" && items[1].GetString() == "new-4" && *items[2].GetDict().FindString("id") == "gone");
  }
  // The source is untouched, and the result with the copy added is a valid set of folders.
  CHECK(*crescent::FindSidebarFolder(placed, id('a'))->FindString("space_id") == space);
  {
    base::DictValue registry;
    registry.Set("version", 1);
    base::ListValue spaces;
    for (const std::string& each : {space, other}) {
      base::DictValue record;
      record.Set("id", each);
      record.Set("name", each == space ? "Home" : "Work");
      spaces.Append(std::move(record));
    }
    registry.Set("spaces", std::move(spaces));
    base::DictValue added = placed.Clone();
    for (const auto& record : copy->records) added.FindList("folders")->Append(record.Clone());
    CHECK(crescent::IsValidSidebarFolders(placed, registry));
    CHECK(crescent::IsValidSidebarFolders(added, registry));
    CHECK_EQ(crescent::FolderSubtreeIds(added, copy->root).size(), 4u);
  }

  // What a drop says when it cannot: the sidebar's own words, and the first reason wins.
  using crescent::BoardDropFacts;
  using crescent::BoardReach;
  CHECK(crescent::BoardDropRefusal({}).empty());
  CHECK(crescent::BoardDropRefusal({.folder = true, .reach = BoardReach::kOtherProfile}).empty());
  CHECK(crescent::BoardDropRefusal({.not_carried = true, .reach = BoardReach::kOtherProfile, .to_favorites = true}) == u"That page can't move to another Profile");
  CHECK(crescent::BoardDropRefusal({.not_carried = true, .reach = BoardReach::kOtherSpace}).empty());
  CHECK(crescent::BoardDropRefusal({.split = true}).empty());  // a split view's row reorders within its Space
  CHECK(crescent::BoardDropRefusal({.split = true, .reach = BoardReach::kOtherSpace}) == u"Split views can't move to another Space yet");
  CHECK(crescent::BoardDropRefusal({.split = true, .reach = BoardReach::kOtherProfile}) == u"Split views can't move to another Space yet");
  CHECK(crescent::BoardDropRefusal({.folder = true, .holds_split = true, .reach = BoardReach::kOtherSpace}).empty());
  CHECK(!crescent::BoardDropRefusal({.folder = true, .holds_split = true, .reach = BoardReach::kOtherProfile}).empty());
  CHECK(crescent::BoardDropRefusal({.holds_snapshot = true, .reach = BoardReach::kOtherProfile}) == u"Saved pages (snapshots) can't move to another Profile yet");
  CHECK(crescent::BoardDropRefusal({.holds_snapshot = true, .reach = BoardReach::kOtherSpace}).empty());  // a file stays in its Profile's folder: within the Profile it is fine
  CHECK(crescent::BoardDropRefusal({.holds_snapshot = true}).empty());
  CHECK(crescent::BoardDropRefusal({.reach = BoardReach::kOtherProfile, .target_window = false}) == u"Open a window of that Profile first");
  CHECK(crescent::BoardDropRefusal({.reach = BoardReach::kOtherSpace, .target_window = false}).empty());  // the Profile's own window moves it
  CHECK(crescent::BoardDropRefusal({.rule_blocks = true}) == u"Choose Manual to reorder");
  CHECK(crescent::BoardDropRefusal({.folder = true, .into_itself = true}) == u"A folder can't go inside itself");
  CHECK(crescent::BoardDropRefusal({.folder = true, .too_deep = true}) == u"Folders can't nest that deep");
  CHECK(crescent::BoardDropRefusal({.target_unwritable = true}) == u"That Space can't be changed right now");
  // Near a list's edges it scrolls: up near the top, down near the bottom, faster the closer to the edge; not outside it or in the middle.
  CHECK_EQ(crescent::BoardListScrollStep(100, 400, 250), 0);
  CHECK(crescent::BoardListScrollStep(100, 400, 101) < 0);
  CHECK(crescent::BoardListScrollStep(100, 400, 399) > 0);
  CHECK(crescent::BoardListScrollStep(100, 400, 101) < crescent::BoardListScrollStep(100, 400, 120));
  CHECK(crescent::BoardListScrollStep(100, 400, 399) > crescent::BoardListScrollStep(100, 400, 380));
  CHECK_EQ(crescent::BoardListScrollStep(100, 400, 99), 0);
  CHECK_EQ(crescent::BoardListScrollStep(100, 400, 400), 0);
  // Windows' wheel over a row that only scrolls sideways: a notch down or a tilt to the right goes further along.
  CHECK_EQ(crescent::SidewaysWheelDelta(0, -120), -120);
  CHECK_EQ(crescent::SidewaysWheelDelta(0, 120), 120);
  CHECK_EQ(crescent::SidewaysWheelDelta(120, 0), -120);
  CHECK_EQ(crescent::SidewaysWheelDelta(-40, 3), 40);
  // A card's list keeps a vertical wheel while it can scroll that way; at its end, and for a sideways wheel, the board gets it.
  CHECK(crescent::ListKeepsWheel(0, -120, 0, 900, 300));
  CHECK(!crescent::ListKeepsWheel(0, 120, 0, 900, 300));
  CHECK(crescent::ListKeepsWheel(0, 120, 200, 900, 300));
  CHECK(!crescent::ListKeepsWheel(0, -120, 600, 900, 300));
  CHECK(!crescent::ListKeepsWheel(0, -120, 0, 300, 300));
  CHECK(!crescent::ListKeepsWheel(120, 0, 200, 900, 300));
  CHECK(!crescent::ListKeepsWheel(60, -30, 200, 900, 300));
  std::cout << "SPACES_BOARD_PASS\n";
}

// A card's Today on the Spaces page (spaces_today_policy.h): which section the pointer is in, where in Today a drop lands (the sidebar's own slot and line rules, over the rows that stay, sorted by
// where they show), what the line looks like in an empty Today, and which move a drop is.
void SpacesTodayCard() {
  using crescent::CardMove;
  using crescent::CardZone;
  // The divider is 24 tall at y 300; Today's rows (28 tall, 2 apart) follow it: 330, 360, 390.
  const gfx::Rect divider(10, 300, 240, 24);
  const std::optional<gfx::Rect> line_at = divider;
  const std::vector<gfx::Rect> today = {gfx::Rect(10, 330, 240, 28), gfx::Rect(10, 360, 240, 28), gfx::Rect(10, 390, 240, 28)};
  // The pinned rows are above the divider's middle, Today's below it; with no divider (no window) every point is the pinned rows'.
  CHECK(crescent::CardZoneAt(std::nullopt, line_at, 250) == CardZone::kPinned);
  CHECK(crescent::CardZoneAt(std::nullopt, line_at, 311) == CardZone::kPinned);
  CHECK(crescent::CardZoneAt(std::nullopt, line_at, 312) == CardZone::kToday);
  CHECK(crescent::CardZoneAt(std::nullopt, line_at, 500) == CardZone::kToday);
  CHECK(crescent::CardZoneAt(std::nullopt, std::nullopt, 500) == CardZone::kPinned);
  // The slot: before the first row whose middle is below the pointer, else after the last.
  CHECK_EQ(crescent::TodaySlotAt(today, 335).slot, size_t(0));
  CHECK_EQ(crescent::TodaySlotAt(today, 345).slot, size_t(1));  // the first row's middle is 344
  CHECK_EQ(crescent::TodaySlotAt(today, 375).slot, size_t(2));
  CHECK_EQ(crescent::TodaySlotAt(today, 405).slot, size_t(3));
  CHECK_EQ(crescent::TodaySlotAt(today, 900).slot, size_t(3));
  CHECK_EQ(crescent::TodaySlotAt({}, 400).slot, size_t(0));
  // Rows found out of order (a moved tab's view is last among its siblings) are sorted by where they show: the slot and the neighbours name the row at that place.
  const std::vector<gfx::Rect> shuffled = {today[2], today[0], today[1]};
  const crescent::TodaySlot between = crescent::TodaySlotAt(shuffled, 375);
  CHECK_EQ(between.slot, size_t(2));
  CHECK(between.sorted == today);
  const crescent::TodayNeighbours inside = crescent::TodayNeighboursOf(between);
  CHECK(inside.before.has_value() && !inside.after.has_value());
  CHECK_EQ(*inside.before, size_t(0));  // the row at the third place is shuffled[0]
  const crescent::TodayNeighbours at_end = crescent::TodayNeighboursOf(crescent::TodaySlotAt(shuffled, 900));
  CHECK(!at_end.before.has_value() && at_end.after.has_value());
  CHECK_EQ(*at_end.after, size_t(0));   // the last row is shuffled[0] too
  const crescent::TodayNeighbours at_top = crescent::TodayNeighboursOf(crescent::TodaySlotAt(shuffled, 320));
  CHECK(at_top.before.has_value());
  CHECK_EQ(*at_top.before, size_t(1));  // the first row is shuffled[1]
  CHECK(!crescent::TodayNeighboursOf(crescent::TodaySlotAt({}, 320)).before.has_value());
  CHECK(!crescent::TodayNeighboursOf(crescent::TodaySlotAt({}, 320)).after.has_value());
  // The line is 3 px high, at the slot's edge of the rows' x and width: just above a row, just under the last, just under the divider in an empty Today.
  const crescent::TodaySlot first = crescent::TodaySlotAt(today, 335);
  const gfx::Rect above = crescent::TodayInsertionLine(first.sorted, first.slot, divider);
  CHECK_EQ(above.height(), 3);
  CHECK_EQ(above.x(), 10);
  CHECK_EQ(above.width(), 240);
  CHECK(above.CenterPoint().y() >= 325 && above.CenterPoint().y() <= 330);
  const crescent::TodaySlot last = crescent::TodaySlotAt(today, 900);
  const gfx::Rect under = crescent::TodayInsertionLine(last.sorted, last.slot, divider);
  CHECK_EQ(under.height(), 3);
  CHECK(under.y() >= 415 && under.y() <= 418);
  const gfx::Rect empty = crescent::TodayInsertionLine({}, 0, divider);
  CHECK_EQ(empty.height(), 3);
  CHECK(empty.y() >= divider.bottom() - 2 && empty.y() <= divider.bottom());
  CHECK(empty.x() > divider.x() && empty.right() < divider.right());
  // A Today row dropped where it already is does nothing: its place among the others is the slot.
  CHECK(crescent::TodaySlotIsOwnPlace(1, 1));
  CHECK(!crescent::TodaySlotIsOwnPlace(2, 1));
  // The moves: another Profile's is its own; within a Profile Today and pinned say what it is, and the same Space or another matters for pins only.
  CHECK(crescent::CardMoveFor(false, false, true, true) == CardMove::kPinnedPlace);
  CHECK(crescent::CardMoveFor(false, false, true, false) == CardMove::kPinnedToSpace);
  CHECK(crescent::CardMoveFor(true, false, true, true) == CardMove::kTodayToPinned);
  CHECK(crescent::CardMoveFor(true, false, true, false) == CardMove::kTodayToPinned);
  CHECK(crescent::CardMoveFor(true, true, true, true) == CardMove::kTodayToToday);
  CHECK(crescent::CardMoveFor(true, true, true, false) == CardMove::kTodayToToday);
  CHECK(crescent::CardMoveFor(false, true, true, true) == CardMove::kToToday);
  CHECK(crescent::CardMoveFor(false, true, true, false) == CardMove::kToToday);
  for (const bool from_today : {false, true})
    for (const bool to_today : {false, true})
      for (const bool same_space : {false, true}) CHECK(crescent::CardMoveFor(from_today, to_today, false, same_space) == CardMove::kAcrossProfiles);
  // What is refused: a folder in Today, a tab of a group anywhere, a split view into another Space or between Today and the pins; the rest goes.
  using crescent::BoardReach;
  // The Favorites at the top of a card: single pages, with the words of the sidebar's own drag; the grid of any card of the Profile is the same one.
  CHECK(crescent::BoardDropRefusal({.folder = true, .to_favorites = true}) == u"Folders can't be Favorites");
  CHECK(crescent::BoardDropRefusal({.split = true, .to_favorites = true}) == u"Split views can't be Favorites");
  CHECK(crescent::BoardDropRefusal({.split = true, .from_today = true, .reach = BoardReach::kOtherProfile, .to_favorites = true}) == u"Split views can't be Favorites");
  CHECK(crescent::BoardDropRefusal({.from_today = true, .grouped = true, .to_favorites = true}) == u"A tab in a tab group can't be moved here yet");
  CHECK(crescent::BoardDropRefusal({.holds_snapshot = true, .reach = BoardReach::kOtherProfile, .to_favorites = true}) == u"Saved pages (snapshots) can't move to another Profile yet");
  CHECK(crescent::BoardDropRefusal({.reach = BoardReach::kOtherProfile, .target_window = false, .to_favorites = true}) == u"Open a window of that Profile first");
  CHECK(crescent::BoardDropRefusal({.reach = BoardReach::kOtherProfile, .to_favorites = true}).empty());
  for (const bool from_today : {false, true})
    for (const bool same_space : {false, true})
      for (const bool favorite : {false, true}) {
        CHECK(crescent::CardMoveFor(from_today, false, true, same_space, favorite, true) == CardMove::kToFavorites);
        CHECK(crescent::CardMoveFor(from_today, false, false, same_space, favorite, true) == CardMove::kAcrossProfiles);
      }
  // A Favorite taken to the pins of any Space, also of the one it was made in, comes from outside them.
  CHECK(crescent::CardMoveFor(false, false, true, true, true) == CardMove::kPinnedToSpace);
  CHECK(crescent::CardMoveFor(false, false, true, false, true) == CardMove::kPinnedToSpace);
  CHECK(crescent::CardMoveFor(false, true, true, true, true) == CardMove::kToToday);
  CHECK(crescent::BoardDropRefusal({.folder = true, .to_today = true}) == u"A folder can't go to Today");
  CHECK(crescent::BoardDropRefusal({.from_today = true, .grouped = true}) == u"A tab in a tab group can't be moved here yet");
  CHECK(crescent::BoardDropRefusal({.split = true, .from_today = true, .to_today = true, .reach = BoardReach::kOtherSpace}) == u"Split views can't move to another Space yet");
  CHECK(crescent::BoardDropRefusal({.split = true, .from_today = true, .to_today = false}) == u"Split views stay in their section");
  CHECK(crescent::BoardDropRefusal({.split = true, .from_today = false, .to_today = true}) == u"Split views stay in their section");
  CHECK(crescent::BoardDropRefusal({.split = true, .from_today = true, .to_today = true}).empty());  // reordered within Today
  CHECK(crescent::BoardDropRefusal({.from_today = true, .to_today = true, .reach = BoardReach::kOtherSpace}).empty());
  CHECK(crescent::BoardDropRefusal({.from_today = true, .to_today = true, .reach = BoardReach::kOtherProfile, .target_window = false}) == u"Open a window of that Profile first");
  CHECK(crescent::BoardDropRefusal({.from_today = true, .to_today = false, .reach = BoardReach::kOtherProfile}).empty());
  CHECK(crescent::BoardDropRefusal({.to_today = true, .holds_snapshot = true, .reach = BoardReach::kOtherProfile}) == u"Saved pages (snapshots) can't move to another Profile yet");
  std::cout << "SPACES_TODAY_PASS\n";
}

// A card's Snoozed section on the Spaces page (spaces_snoozed_policy.h): its words, which snoozed pins a refresh builds again, how its fold is kept, the zone it is in the pointer's eyes, and what a drop
// on it says.
void SpacesSnoozedCard() {
  using crescent::CardZone;
  // The header's words, as the sidebar's: the fold's glyph and the count.
  CHECK(crescent::SnoozedHeaderText(3, true) == u"\u25BE Snoozed  3");
  CHECK(crescent::SnoozedHeaderText(12, false) == u"\u25B8 Snoozed  12");
  CHECK(std::u16string(crescent::kWakeAllLabel) == u"Wake All");
  // The fold: the section starts open; its key in the page's set means it was folded.
  CHECK(crescent::SnoozedSectionOpen(false));
  CHECK(!crescent::SnoozedSectionOpen(true));
  // What a refresh compares: identity and wake time in order. The same pins are the same; a pin more or less, a new time, or another order is a change; a title is not in it.
  const std::vector<crescent::SnoozedPinFact> two = {{"a", 100}, {"b", 200}};
  CHECK(crescent::SnoozedSignature(two) == crescent::SnoozedSignature({{"a", 100}, {"b", 200}}));
  CHECK(crescent::SnoozedSignature(two) != crescent::SnoozedSignature({{"a", 100}}));
  CHECK(crescent::SnoozedSignature(two) != crescent::SnoozedSignature({{"a", 100}, {"b", 300}}));
  CHECK(crescent::SnoozedSignature(two) != crescent::SnoozedSignature({{"b", 200}, {"a", 100}}));
  CHECK(crescent::SnoozedSignature(two) != crescent::SnoozedSignature({{"a", 1001}, {"b", 200}}));  // the id and the time do not run together
  CHECK(crescent::SnoozedSignature({}).empty());
  // The pointer: the section (its header's top to its last row's bottom) is its own zone; above it the pinned rows, and below it the divider's halves decide as before.
  const gfx::Rect snoozed(10, 220, 240, 84);  // the header, two rows
  const gfx::Rect divider(10, 306, 240, 24);
  CHECK(crescent::CardZoneAt(snoozed, divider, 200) == CardZone::kPinned);
  CHECK(crescent::CardZoneAt(snoozed, divider, 219) == CardZone::kPinned);
  CHECK(crescent::CardZoneAt(snoozed, divider, 220) == CardZone::kSnoozed);
  CHECK(crescent::CardZoneAt(snoozed, divider, 260) == CardZone::kSnoozed);
  CHECK(crescent::CardZoneAt(snoozed, divider, 303) == CardZone::kSnoozed);
  CHECK(crescent::CardZoneAt(snoozed, divider, 304) == CardZone::kPinned);  // the gap under the last row, over the divider's middle (318)
  CHECK(crescent::CardZoneAt(snoozed, divider, 317) == CardZone::kPinned);
  CHECK(crescent::CardZoneAt(snoozed, divider, 318) == CardZone::kToday);
  CHECK(crescent::CardZoneAt(snoozed, divider, 500) == CardZone::kToday);
  // A card with no window has no divider, and may still list nothing under it: the section alone.
  CHECK(crescent::CardZoneAt(snoozed, std::nullopt, 260) == CardZone::kSnoozed);
  CHECK(crescent::CardZoneAt(snoozed, std::nullopt, 400) == CardZone::kPinned);
  // A folded section is its header alone.
  CHECK(crescent::CardZoneAt(gfx::Rect(10, 220, 240, 24), divider, 230) == CardZone::kSnoozed);
  CHECK(crescent::CardZoneAt(gfx::Rect(10, 220, 240, 24), divider, 250) == CardZone::kPinned);
  // What a drop on the section says, whatever else is true of the row (a snoozed pin dragged over its own section, a folder, a Today tab, another Profile's row).
  CHECK(crescent::BoardDropRefusal({.to_snoozed = true}) == u"Can't snooze by dragging");
  CHECK(crescent::BoardDropRefusal({.folder = true, .to_snoozed = true}) == u"Can't snooze by dragging");
  CHECK(crescent::BoardDropRefusal({.from_today = true, .to_snoozed = true, .reach = crescent::BoardReach::kOtherProfile}) == u"Can't snooze by dragging");
  // A snoozed row dragged out lands as a pin does: the same moves, with nothing special for where it started.
  CHECK(crescent::CardMoveFor(false, false, true, true) == crescent::CardMove::kPinnedPlace);
  CHECK(crescent::CardMoveFor(false, false, true, false) == crescent::CardMove::kPinnedToSpace);
  CHECK(crescent::CardMoveFor(false, true, true, true) == crescent::CardMove::kToToday);
  CHECK(crescent::BoardDropRefusal({.reach = crescent::BoardReach::kOtherProfile}).empty());
  std::cout << "SPACES_SNOOZED_PASS\n";
}

void SpacePictures() {
  using crescent::PictureRect;
  // Retina: the request is the DIP area. Scaled here too, it asked for twice the height from twice the offset.
  const PictureRect visible{12, 140, 260, 400};
  for (const float scale : {1.0f, 1.5f, 2.0f, 3.0f}) {
    // The request goes in as the DIP area. cc scales it once: the bitmap it returns is the area times the scale, and the
    // plan expected exactly that. An area scaled before the request (the first version's bug) is scaled twice by cc, and
    // its bitmap is neither the expected size nor the picture asked for.
    const crescent::PictureCopyPlan plan = crescent::PlanPictureCopy(visible, scale);
    CHECK(plan.request_area == visible);
    const auto [cc_width, cc_height] = crescent::CcCopyPixelSize(plan.request_area, scale);
    CHECK_EQ(cc_width, plan.pixel_width);
    CHECK_EQ(cc_height, plan.pixel_height);
    CHECK(crescent::CopyHasRequestedSize(cc_width, cc_height, scale, visible));
    if (scale > 1.0f) {
      const crescent::PictureRect prescaled{static_cast<int>(visible.x * scale), static_cast<int>(visible.y * scale),
                                            static_cast<int>(visible.width * scale), static_cast<int>(visible.height * scale)};
      const auto [twice_width, twice_height] = crescent::CcCopyPixelSize(prescaled, scale);
      CHECK(twice_width != plan.pixel_width && twice_height != plan.pixel_height);
      CHECK(!crescent::CopyHasRequestedSize(twice_width, twice_height, scale, visible));
    }
    const int pixel_width = plan.pixel_width;
    const int pixel_height = plan.pixel_height;
    // It draws at its own DIP size, not stretched into any other rectangle.
    const PictureRect drawn = crescent::PictureDrawRect(12, 0, pixel_width, pixel_height, scale);
    CHECK(std::abs(drawn.width - visible.width) <= 1 && std::abs(drawn.height - visible.height) <= 1);
  }
  const PictureRect retina = crescent::PictureDrawRect(0, 0, 520, 800, 2.0f);
  CHECK_EQ(retina.width, 260);
  CHECK_EQ(retina.height, 400);
  CHECK(!crescent::CopyHasRequestedSize(520, 800, 0.0f, visible));
  CHECK(!crescent::CopyHasRequestedSize(520, 800, 2.0f, PictureRect{}));
  CHECK(crescent::PlanPictureCopy(visible, 0.0f).request_area.empty());
  CHECK(crescent::PlanPictureCopy(PictureRect{}, 2.0f).request_area.empty());
  // Where the lists start: below the Favorites, or at the list's top once scrolled past them.
  CHECK_EQ(crescent::ListsTop(100, 0, 90), 190);
  CHECK_EQ(crescent::ListsTop(100, 30, 90), 160);
  CHECK_EQ(crescent::ListsTop(100, 120, 90), 100);
  // The sidebar's one list scroller can be scrolled so that the Favorites are above what shows: the lists never start above its viewport (here 100).
  CHECK_EQ(crescent::ListsTopIn(crescent::ListsTop(-40, 0, 90), 100), 100);
  CHECK_EQ(crescent::ListsTopIn(crescent::ListsTop(100, 0, 90), 100), 190);
  CHECK_EQ(crescent::ListsTopIn(crescent::ListsTop(100, 120, 90), 100), 100);
  // A part keeps its place relative to the lists' top, so another window with a different Favorites height places it
  // from its own: one Favorites row (90) in the neighbour, two rows (180) here.
  const PictureRect neighbour_part{12, 100 + 90 + 8, 260, 300};
  const int neighbour_top = crescent::ListsTop(100, 0, 90);
  const PictureRect stored = crescent::StorePicturePart(neighbour_part, neighbour_top);
  CHECK_EQ(stored.y, 8);
  const int here_top = crescent::ListsTop(100, 0, 180);
  const PictureRect here = crescent::PlacePicturePart(stored, here_top);
  CHECK_EQ(here.y, 288);
  CHECK(here.y >= 100 + 180);  // never over the second Favorites row
  // Clipped to this window's lists, even when the neighbour's list was taller.
  const PictureRect lists{12, here_top, 260, 200};
  const auto clipped = crescent::ClipPicturePart(here, lists);
  CHECK(clipped.has_value());
  CHECK_EQ(clipped->y, 288);
  CHECK_EQ(clipped->bottom(), here_top + 200);
  CHECK(!crescent::ClipPicturePart(PictureRect{12, here_top + 300, 260, 50}, lists).has_value());
  // The picture is dropped at another width or scale.
  CHECK(crescent::PictureFitsSidebar(260, 2.0f, 260, 2.0f));
  CHECK(!crescent::PictureFitsSidebar(260, 2.0f, 280, 2.0f));
  CHECK(!crescent::PictureFitsSidebar(260, 2.0f, 260, 1.0f));
  CHECK(!crescent::PictureFitsSidebar(0, 2.0f, 0, 2.0f));
  // Freshness: the same tabs and scroll mean no readback on the first swipe frame.
  uint64_t first = crescent::SignatureStart();
  uint64_t second = crescent::SignatureStart();
  for (const uint64_t value : {3ull, 1ull, 0xBEEFull}) {
    first = crescent::FoldSignature(first, value);
    second = crescent::FoldSignature(second, value);
  }
  CHECK(crescent::PictureIsFresh(first, second, true));
  CHECK(!crescent::PictureIsFresh(first, second, false));
  CHECK(!crescent::PictureIsFresh(first, crescent::FoldSignature(second, 1), true));
  // The window swap waits for a frame only when both windows are on screen the ordinary way.
  crescent::WindowSwapFacts facts;
  CHECK(crescent::ShouldAwaitFirstFrame(facts));
  CHECK(crescent::ShouldCopyBounds(facts));
  facts.source_minimized = true;
  CHECK(!crescent::ShouldAwaitFirstFrame(facts));
  facts = {};
  facts.source_fullscreen = true;
  CHECK(!crescent::ShouldAwaitFirstFrame(facts));
  CHECK(!crescent::ShouldCopyBounds(facts));
  facts = {};
  facts.target_fullscreen = true;
  CHECK(!crescent::ShouldAwaitFirstFrame(facts));
  // The window state a switch carries. Without a maximized or minimized window it only copies the bounds.
  crescent::WindowStateFacts state;
  crescent::WindowStatePlan plan = crescent::PlanWindowState(state);
  CHECK(plan.set_bounds && !plan.use_restored_bounds && !plan.changes_state());
  state.same_bounds = true;  // There already, perhaps snapped: left alone.
  plan = crescent::PlanWindowState(state);
  CHECK(!plan.set_bounds && !plan.changes_state());
  state.target_minimized = true;
  plan = crescent::PlanWindowState(state);
  CHECK(plan.restore && plan.set_bounds && !plan.use_restored_bounds && !plan.maximize);
  // A maximized source maximizes the target, from the source's restored place.
  state = {};
  state.source_maximized = true;
  plan = crescent::PlanWindowState(state);
  CHECK(!plan.restore && plan.set_bounds && plan.use_restored_bounds && plan.maximize);
  state.target_maximized = true;  // Maximized elsewhere: restored, moved, maximized again.
  plan = crescent::PlanWindowState(state);
  CHECK(plan.restore && plan.set_bounds && plan.use_restored_bounds && plan.maximize);
  state.same_place = true;  // Already right: left alone.
  plan = crescent::PlanWindowState(state);
  CHECK(!plan.set_bounds && !plan.changes_state());
  state.target_minimized = true;  // Right place but minimized.
  plan = crescent::PlanWindowState(state);
  CHECK(plan.restore && plan.maximize);
  // A restored (or snapped) source un-maximizes the target first.
  state = {};
  state.target_maximized = true;
  plan = crescent::PlanWindowState(state);
  CHECK(plan.restore && plan.set_bounds && !plan.use_restored_bounds && !plan.maximize);
  // A minimized source's bounds are off the screen: its restored ones are copied, maximized or not.
  state = {};
  state.source_minimized = true;
  plan = crescent::PlanWindowState(state);
  CHECK(plan.set_bounds && plan.use_restored_bounds && !plan.changes_state());
  state.source_maximized = true;
  plan = crescent::PlanWindowState(state);
  CHECK(plan.use_restored_bounds && plan.maximize);
  // Maximizing happens on the screen the bounds are on.
  const crescent::PictureRect screen{1920, 0, 1920, 1040};
  CHECK((crescent::RectToMaximizeFrom({2000, 100, 800, 600}, screen) == crescent::PictureRect{2000, 100, 800, 600}));
  CHECK((crescent::RectToMaximizeFrom({100, 100, 800, 600}, screen) == crescent::PictureRect{2480, 220, 800, 600}));
  CHECK((crescent::RectToMaximizeFrom({0, 0, 3000, 2000}, screen) == crescent::PictureRect{1920, 0, 1920, 1040}));
  // A hidden window's bounds are prepared only between windows that are not maximized.
  CHECK(crescent::MayPrepareBounds(false, false));
  CHECK(!crescent::MayPrepareBounds(true, false));
  CHECK(!crescent::MayPrepareBounds(false, true));
  facts = {};
  facts.source_visible = false;
  CHECK(!crescent::ShouldAwaitFirstFrame(facts));
  CHECK(crescent::kFirstFrameTimeoutMs <= 250);
  CHECK(crescent::MayHideAfterSwap(false));
  CHECK(!crescent::MayHideAfterSwap(true));  // A -> B -> A: the first swap must not hide the front window.
  // The target takes the source's place in the stack: directly above it, key only if the source was.
  facts = {};
  CHECK(crescent::ShouldStackAboveSource(facts));
  CHECK(crescent::ShouldActivateTarget(facts));
  facts.source_active = false;  // Another window (a panel, DevTools) was key: it stays key, and above.
  CHECK(crescent::ShouldStackAboveSource(facts));
  CHECK(!crescent::ShouldActivateTarget(facts));
  facts = {};
  facts.source_fullscreen = true;  // A Space of its own: not stacked, shown in front.
  CHECK(!crescent::ShouldStackAboveSource(facts));
  CHECK(crescent::ShouldActivateTarget(facts));
  facts = {};
  facts.source_active = false;
  facts.source_minimized = true;  // Nothing on screen to take the place of: shown in front.
  CHECK(!crescent::ShouldStackAboveSource(facts));
  CHECK(crescent::ShouldActivateTarget(facts));
  // Startup: only windows the session restore made after a crash, of a Profile other than the front one, are hidden.
  crescent::StartupWindowFacts start;
  start.restored_by_session = true;
  start.last_exit_crashed = true;
  start.front_known = true;
  start.opened_at_start = true;
  start.first_restore_of_profile = true;
  CHECK(crescent::ShouldHideAfterCrash(start));
  auto without = [&](auto change) {
    auto copy = start;
    change(copy);
    return crescent::ShouldHideAfterCrash(copy);
  };
  CHECK(!without([](auto& f) { f.restored_by_session = false; }));  // The person's own window (Profile picker, a link, --profile-directory).
  CHECK(!without([](auto& f) { f.last_exit_crashed = false; }));     // A normal quit: every window comes back as it was.
  CHECK(!without([](auto& f) { f.front_known = false; }));           // Nothing says which is in front: all stay.
  CHECK(!without([](auto& f) { f.is_front_profile = true; }));       // The front Profile's own window.
  CHECK(!without([](auto& f) { f.hidden_mark = true; }));            // Hidden by its own mark, on its own path.
  // The exit type stays "crashed" all run: a Profile opened later (picker, Dock) and restored from its bubble is not
  // that Profile's first restore of the run, so its windows are never hidden.
  CHECK(!without([](auto& f) { f.opened_at_start = false; }));       // Opened later, from a menu or by its Space: asked for.
  CHECK(!without([](auto& f) { f.first_restore_of_profile = false; }));
  CHECK(crescent::kFirstRestoreWindowMs >= 500 && crescent::kFirstRestoreWindowMs <= 5000);
  // What says which Profile the person is in: not a window the start brings up, before, while or just after its Profile's session is put back.
  CHECK(!crescent::ActivationIsThePersons(/*restoring=*/false, /*restored=*/false, /*ms_since_start_opened_it=*/200));  // Shown before the restore says so.
  CHECK(!crescent::ActivationIsThePersons(true, false, 300));
  CHECK(!crescent::ActivationIsThePersons(true, false, std::nullopt));
  CHECK(crescent::ActivationIsThePersons(false, true, 3000));                          // Its restore is over: a click on it.
  CHECK(crescent::ActivationIsThePersons(false, false, std::nullopt));                 // A Profile the person opened themselves.
  CHECK(crescent::ActivationIsThePersons(false, false, crescent::kStartActivationsMs));  // Opened at the start with nothing to restore: after a while it counts.
  // A swap that left the target inactive still makes it the last active browser, but never pulls Crescent forward.
  CHECK(crescent::ShouldActivateAfterSwap(true, false, false));
  CHECK(crescent::ShouldActivateAfterSwap(false, true, true));    // Settings was key; the hidden source was the last active.
  CHECK(!crescent::ShouldActivateAfterSwap(false, true, false));  // Another app is in front.
  CHECK(!crescent::ShouldActivateAfterSwap(false, false, true));  // The source was not the last active browser: nothing to fix.
  CHECK(crescent::MayHideMarkedWindow(false, false));
  CHECK(crescent::MayHideMarkedWindow(true, false));
  CHECK(!crescent::MayHideMarkedWindow(true, true));  // An old hidden mark never hides the front Profile's window.
  CHECK(crescent::MayHideMarkedWindow(false, true));
  // Getting the other Profiles' windows ready: only at a quiet moment, nearest Profile first, each once.
  crescent::PrepareFacts quiet;
  CHECK(crescent::MayPrepareNow(quiet));
  for (auto change : {+[](crescent::PrepareFacts& f) { f.front_visible = false; }, +[](crescent::PrepareFacts& f) { f.front_minimized = true; },
                      +[](crescent::PrepareFacts& f) { f.front_fullscreen = true; }, +[](crescent::PrepareFacts& f) { f.app_active = false; },
                      +[](crescent::PrepareFacts& f) { f.switch_running = true; }, +[](crescent::PrepareFacts& f) { f.restore_running = true; },
                      +[](crescent::PrepareFacts& f) { f.shutting_down = true; }, +[](crescent::PrepareFacts& f) { f.idle_ms = 4999; }}) {
    crescent::PrepareFacts busy;
    change(busy);
    CHECK(!crescent::MayPrepareNow(busy));
  }
  const std::vector<std::string> prepare_row{"Default", "Default", "Profile 1", "Profile 2", "Profile 2", "Profile 3"};
  std::set<std::string> prepared;
  CHECK_EQ(*crescent::NextProfileToPrepare(prepare_row, "Default", prepared), "Profile 1");
  prepared.insert("Profile 1");
  CHECK_EQ(*crescent::NextProfileToPrepare(prepare_row, "Default", prepared), "Profile 2");
  CHECK_EQ(*crescent::NextProfileToPrepare(prepare_row, "Profile 2", {}), "Profile 3");  // After the front one.
  CHECK_EQ(*crescent::NextProfileToPrepare(prepare_row, "Profile 3", {}), "Default");    // Wrapping.
  CHECK_EQ(*crescent::NextProfileToPrepare(prepare_row, "Unknown", {}), "Default");      // A front not in the row: from the first.
  prepared = {"Profile 1", "Profile 2", "Profile 3"};
  CHECK(!crescent::NextProfileToPrepare(prepare_row, "Default", prepared).has_value());  // All ready.
  CHECK(!crescent::NextProfileToPrepare({}, "Default", {}).has_value());
  CHECK(!crescent::NextProfileToPrepare({"Default", "Default"}, "Default", {}).has_value());  // Only the front Profile.
  quiet.idle_ms = crescent::kPrepareIdleMs;
  CHECK(crescent::MayPrepareNow(quiet));  // Idle for the whole time asked.
  CHECK(crescent::kPrepareIdleMs >= 5000 && crescent::kPrepareFirstDelayMs >= 5000);
  // The frame's blend leaves infobars and the split resize handle uncovered.
  CHECK(crescent::FrameBlendKeepsClear("InfoBarContainerView"));
  CHECK(crescent::FrameBlendKeepsClear("MultiContentsResizeArea"));
  CHECK(crescent::FrameBlendKeepsClear("MultiContentsResizeHandle"));
  CHECK(!crescent::FrameBlendKeepsClear("ContentsContainerView"));
  CHECK(!crescent::FrameBlendKeepsClear("BrowserView"));
  // The frame blend paints the window minus the sidebar and the page cards.
  const PictureRect window{0, 0, 1000, 700};
  const std::vector<PictureRect> holes{{0, 0, 260, 700}, {266, 52, 728, 642}};
  const auto margin = crescent::SubtractPictureRects(window, holes);
  long area = 0;
  for (const PictureRect& rect : margin) {
    area += static_cast<long>(rect.width) * rect.height;
    for (const PictureRect& hole : holes) CHECK(!crescent::IntersectPictureRects(rect, hole).has_value());
  }
  CHECK_EQ(area, 1000L * 700 - 260L * 700 - 728L * 642);
  CHECK(crescent::SubtractPictureRects(window, {window}).empty());
  CHECK_EQ(crescent::SubtractPictureRects(window, {}).size(), 1u);
  CHECK(crescent::SubtractPictureRects(PictureRect{}, {}).empty());
  CHECK_EQ(crescent::BlendOpacity(140, 280), 0.5);
  CHECK_EQ(crescent::BlendOpacity(-280, 280), 1.0);
  CHECK_EQ(crescent::BlendOpacity(500, 280), 1.0);
  CHECK_EQ(crescent::BlendOpacity(10, 0), 0.0);
  std::cout << "SPACE_PICTURE_PASS\n";
}

// The order of the whole Space row, across Profiles (docs/plans/space-row-shuffle.md).
namespace {
using crescent::SpaceRowItem;
using crescent::SpaceRowProfile;
std::string RowText(const std::vector<SpaceRowItem>& row) {
  std::string out;
  for (const auto& item : row) out += (out.empty() ? "" : " ") + crescent::SpaceRowKey(item);
  return out;
}
std::string KeysText(const std::vector<std::string>& keys) {
  std::string out;
  for (const auto& key : keys) out += (out.empty() ? "" : " ") + key;
  return out;
}
SpaceRowProfile Expanded(const std::string& name, std::vector<std::string> spaces) { return {name, std::move(spaces), false}; }
SpaceRowProfile Collapsed(const std::string& name) { return {name, {}, true}; }
std::vector<SpaceRowItem> Items(const std::string& text) {
  std::vector<SpaceRowItem> out;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find(' ', at);
    if (end == std::string::npos) end = text.size();
    const auto item = crescent::ParseSpaceRowKey(text.substr(at, end - at));
    CHECK(item);
    out.push_back(*item);
    at = end + 1;
  }
  return out;
}
// Every visible icon appears exactly once.
void CheckOnce(const std::vector<SpaceRowProfile>& profiles, const std::vector<std::string>& saved) {
  std::multiset<std::string> want, got;
  for (const auto& profile : profiles) {
    if (profile.collapsed) want.insert(profile.profile);
    for (const auto& space : profile.spaces) want.insert(profile.profile + "/" + space);
  }
  for (const auto& item : crescent::BuildSpaceRow(profiles, saved)) got.insert(crescent::SpaceRowKey(item));
  CHECK(want == got);
}
}  // namespace

// The order of the Space row as the computers of one library share it (SPEC 6.13: order.spaces).
void SpaceRowShared() {
  using namespace crescent;
  // A part is made from the node's id, which is the same on every computer; the folders and the Spaces' ids here are not.
  const auto part = [](char c) { return std::string(kSharedRowPart, c); };
  const auto make = [](std::string folder, std::string of, std::map<std::string, std::string> spaces, bool loaded = true) {
    SharedRowProfile one;
    one.folder = std::move(folder), one.part = std::move(of), one.spaces = std::move(spaces), one.loaded = loaded;
    return one;
  };
  // (what this computer's id of a Space stands for, also when its Profile is not loaded)
  const auto part_of = [&](const SharedRowProfile&, const std::string& space) { return std::string(kSharedRowPart, space.back()); };
  // The owner's two computers, 2027-01-02: five Profiles of one Space, in folders numbered as each computer made them.
  const std::vector<SharedRowProfile> mac = {make("Default", part('1'), {{"m-a", part('a')}}), make("Profile 1", part('2'), {{"m-b", part('b')}}), make("Profile 2", part('3'), {{"m-c", part('c')}})};
  const std::vector<SharedRowProfile> pc = {make("Default", part('1'), {{"w-a", part('a')}}), make("Profile 4", part('2'), {{"w-b", part('b')}}), make("Profile 7", part('3'), {{"w-c", part('c')}})};
  const std::vector<std::string> on_mac = {"Profile 2/m-c", "Default/m-a", "Profile 1/m-b"};
  const std::vector<std::string> shared = SharedRowOf(on_mac, mac, part_of);
  CHECK_EQ(KeysText(shared), part('3') + "." + part('c') + " " + part('1') + "." + part('a') + " " + part('2') + "." + part('b'));
  CHECK_EQ(KeysText(RowFromShared(shared, {}, pc, part_of)), "Profile 7/w-c Default/w-a Profile 4/w-b");
  // There and back it is the same record: nothing goes back and forth.
  CHECK(SharedRowOf(RowFromShared(shared, {}, pc, part_of), pc, part_of) == shared);
  // A Profile that is not loaded keeps the places of its Spaces: the ones it knows by its own list, the others until they are known.
  std::vector<SharedRowProfile> asleep = pc;
  asleep[2] = make("Profile 7", part('3'), {}, false);
  CHECK_EQ(KeysText(RowFromShared(shared, {"Profile 7/w-c"}, asleep, part_of)), "Profile 7/w-c Default/w-a Profile 4/w-b");
  const std::vector<std::string> kept = RowFromShared(shared, {}, asleep, part_of);
  CHECK_EQ(KeysText(kept), "Profile 7/~" + part('c') + " Default/w-a Profile 4/w-b");
  CHECK(SharedRowOf(kept, asleep, part_of) == shared);
  const std::vector<SpaceRowProfile> shows = {Expanded("Default", {"w-a"}), Expanded("Profile 4", {"w-b"}), {.profile = "Profile 7", .spaces = {}, .collapsed = true}};
  CHECK_EQ(RowText(BuildSpaceRow(shows, kept)), "Profile 7 Default/w-a Profile 4/w-b");  // its one icon shows at the first of them
  CHECK_EQ(KeysText(SettleSharedRowKeys(kept, pc)), "Profile 7/w-c Default/w-a Profile 4/w-b");
  // An icon is dragged while a place is still kept for a Space that is not known yet: the place stays, and with it the record's.
  {
    const std::vector<SpaceRowItem> row = BuildSpaceRow(shows, kept);
    const auto drop = PlanSpaceRowDrop(shows, kept, row, row, 2, 1);
    CHECK(drop && KeysText(drop->keys) == "Profile 7/~" + part('c') + " Profile 4/w-b Default/w-a");
    const auto its_own = PlanSpaceRowDrop(shows, kept, row, row, 0, 2);
    CHECK(its_own && KeysText(its_own->keys) == "Default/w-a Profile 4/w-b Profile 7/~" + part('c'));
    // (one that has not arrived in a Profile that is open)
    const std::vector<SpaceRowProfile> open = {Expanded("Default", {"w-a"}), Expanded("Profile 4", {"w-b"})};
    const std::vector<std::string> waits = {"Default/w-a", "Default/~" + part('e'), "Profile 4/w-b"};
    const std::vector<SpaceRowItem> shown = BuildSpaceRow(open, waits);
    CHECK_EQ(RowText(shown), "Default/w-a Profile 4/w-b");
    const auto across = PlanSpaceRowDrop(open, waits, shown, shown, 1, 0);
    CHECK(across.has_value());
    CHECK_EQ(KeysText(WithUnsettledPlaces(across->keys, waits)), "Profile 4/w-b Default/w-a Default/~" + part('e'));
    CHECK_EQ(RowText(BuildSpaceRow(open, WithUnsettledPlaces(across->keys, waits))), "Profile 4/w-b Default/w-a");
    CHECK(WithUnsettledPlaces(drop->keys, kept) == drop->keys);
  }
  CHECK(SettleSharedRowKeys(kept, asleep) == kept);
  // A Profile that is this computer's alone is not in the record, and keeps its place beside what it was beside.
  const std::vector<std::string> with_own = {"Default/w-a", "Work here/x", "Profile 4/w-b", "Profile 7/w-c"};
  CHECK_EQ(KeysText(SharedRowOf(with_own, pc, part_of)), part('1') + "." + part('a') + " " + part('2') + "." + part('b') + " " + part('3') + "." + part('c'));
  CHECK_EQ(KeysText(RowFromShared(shared, with_own, pc, part_of)), "Profile 7/w-c Default/w-a Work here/x Profile 4/w-b");
  CHECK_EQ(KeysText(RowFromShared(shared, {"Work here/x", "Default/w-a"}, pc, part_of)), "Work here/x Profile 7/w-c Default/w-a Profile 4/w-b");
  // A Profile this computer does not have stays in the record it writes, where it was.
  const std::vector<std::string> wide = {part('1'), part('9') + "." + part('d'), part('2'), part('3')};
  CHECK_EQ(KeysText(SharedRowToSend({part('2'), part('1'), part('3')}, wide, pc)), part('2') + " " + part('1') + " " + part('9') + "." + part('d') + " " + part('3'));
  // (a Space of a Profile it does have, and that is gone here, does not)
  CHECK_EQ(KeysText(SharedRowToSend({part('1')}, {part('1'), part('2') + "." + part('e')}, pc)), part('1'));
  // The record is anyone's to write.
  CHECK(CleanSharedRow({"", ".", "x", part('1') + ".", part('1') + "./", part('A'), part('1') + "." + part('a') + "." + part('a'), "../../x", part('1'), part('1')}) == std::vector<std::string>{part('1')});
  CHECK(CleanSharedRow(std::vector<std::string>(1, std::string(5000, 'a'))).empty());
  std::vector<std::string> many;
  for (int i = 0; i < 500; ++i) {
    std::string n = std::to_string(i);
    many.push_back(std::string(kSharedRowPart - n.size(), '0') + n + "." + part('a'));
  }
  CHECK(CleanSharedRow(many).size() == kMaxSharedRow);
  size_t bytes = 20;
  for (const std::string& entry : CleanSharedRow(many)) bytes += entry.size() + 3;
  CHECK(bytes <= 4096);  // a `settings` value
  std::cout << "SPACE_ROW_SHARED_PASS\n";
}

void SpaceRowOrder() {
  using crescent::BuildSpaceRow;
  using crescent::MergeSpaceRowKeys;
  // Five Profiles with one Space each, the owner's browser.
  const std::vector<SpaceRowProfile> five = {Expanded("Default", {"d"}), Expanded("Profile 1", {"p1"}), Expanded("Profile 2", {"p2"}),
                                             Expanded("Profile 3", {"p3"}), Expanded("Profile 4", {"p4"})};
  // An empty list is exactly today's order.
  CHECK_EQ(RowText(BuildSpaceRow(five, {})), "Default/d Profile 1/p1 Profile 2/p2 Profile 3/p3 Profile 4/p4");
  // Any icon goes anywhere, across Profiles: the last to the first place and back.
  const auto moved = crescent::MoveInSpaceRow(BuildSpaceRow(five, {}), 4, 0);
  CHECK_EQ(RowText(moved), "Profile 4/p4 Default/d Profile 1/p1 Profile 2/p2 Profile 3/p3");
  const auto keys = MergeSpaceRowKeys(five, {}, moved);
  CHECK_EQ(KeysText(keys), "Profile 4/p4 Default/d Profile 1/p1 Profile 2/p2 Profile 3/p3");
  CHECK_EQ(RowText(BuildSpaceRow(five, keys)), RowText(moved));
  const auto back = crescent::MoveInSpaceRow(BuildSpaceRow(five, keys), 0, 4);
  CHECK_EQ(RowText(back), "Default/d Profile 1/p1 Profile 2/p2 Profile 3/p3 Profile 4/p4");
  // Go to Space N (and Next/Previous) read this same row: ⌃2 is the second icon.
  CHECK_EQ(crescent::SpaceRowKey(BuildSpaceRow(five, keys)[1]), "Default/d");
  // Spaces of one Profile interleave with another's.
  const std::vector<SpaceRowProfile> two = {Expanded("A", {"a1", "a2"}), Expanded("B", {"b1"})};
  CHECK_EQ(RowText(BuildSpaceRow(two, {"A/a1", "B/b1", "A/a2"})), "A/a1 B/b1 A/a2");
  CHECK_EQ(RowText(BuildSpaceRow(two, {"B/b1", "A/a1", "A/a2"})), "B/b1 A/a1 A/a2");
  // The registry's order wins inside a Profile, whatever the saved keys say.
  CHECK_EQ(RowText(BuildSpaceRow(two, {"A/a2", "B/b1", "A/a1"})), "A/a1 B/b1 A/a2");
  // A Space that sync brings goes after its Profile's last slot: saved A1, B1, A2
  // and a registry of A0, A1, A2.
  const std::vector<SpaceRowProfile> synced = {Expanded("A", {"a0", "a1", "a2"}), Expanded("B", {"b1"})};
  CHECK_EQ(RowText(BuildSpaceRow(synced, {"A/a1", "B/b1", "A/a2"})), "A/a0 B/b1 A/a1 A/a2");
  // A new Space (no slot) follows the Profile's last slot, before the next Profile.
  CHECK_EQ(RowText(BuildSpaceRow(synced, {"A/a1", "A/a2", "B/b1"})), "A/a0 A/a1 A/a2 B/b1");
  CHECK_EQ(RowText(BuildSpaceRow(synced, {"A/a0", "B/b1"})), "A/a0 A/a1 A/a2 B/b1");
  // A Profile with no slot goes at the end, in natural order.
  const std::vector<SpaceRowProfile> three = {Expanded("A", {"a1"}), Expanded("B", {"b1"}), Collapsed("C"), Expanded("D", {"d1"})};
  CHECK_EQ(RowText(BuildSpaceRow(three, {"D/d1", "A/a1"})), "D/d1 A/a1 B/b1 C");
  CHECK_EQ(RowText(BuildSpaceRow(three, {})), "A/a1 B/b1 C D/d1");
  // A deletion after a remote reorder: a2 is gone and the registry is now a3, a1.
  const std::vector<SpaceRowProfile> remote = {Expanded("A", {"a3", "a1"}), Expanded("B", {"b1"})};
  CHECK_EQ(RowText(BuildSpaceRow(remote, {"A/a1", "B/b1", "A/a2", "A/a3"})), "A/a3 B/b1 A/a1");
  CHECK_EQ(KeysText(MergeSpaceRowKeys(remote, {"A/a1", "B/b1", "A/a2", "A/a3"}, Items("A/a3 B/b1 A/a1"))), "A/a3 B/b1 A/a1");
  // Malformed, duplicate and unknown keys are dropped; a key of a Space that is gone is no slot.
  const std::vector<std::string> bad = {"", "/", "A/", "/a1", "A/a1/x", "Z/z", "A/gone", "B/b1", "B/b1", "A/a1", std::string("A/a\x01", 5)};
  CHECK_EQ(KeysText(crescent::CleanSpaceRowKeys(bad, two)), "A/gone B/b1 A/a1");
  CHECK_EQ(RowText(BuildSpaceRow(two, bad)), "B/b1 A/a1 A/a2");
  CHECK(!crescent::ParseSpaceRowKey(""));
  CHECK(!crescent::ParseSpaceRowKey("A/b/c"));
  CHECK(!crescent::ParseSpaceRowKey(std::string(200, 'x')));
  CHECK(crescent::ParseSpaceRowKey("Profile 3"));
  CHECK_EQ(crescent::ParseSpaceRowKey("Profile 3/abc")->space, "abc");
  // A placeholder drag (the Profile-only key) keeps its Spaces together where it is.
  CHECK_EQ(RowText(BuildSpaceRow(two, {"B/b1", "A"})), "B/b1 A/a1 A/a2");
  // A collapsed Profile shows one icon at its first slot and keeps the others.
  const std::vector<SpaceRowProfile> loaded = {Expanded("A", {"a1", "a2"}), Expanded("B", {"b1"})};
  const std::vector<SpaceRowProfile> unloaded = {Collapsed("A"), Expanded("B", {"b1"})};
  const std::vector<std::string> placed = {"A/a1", "B/b1", "A/a2"};
  CHECK_EQ(RowText(BuildSpaceRow(unloaded, placed)), "A B/b1");
  // Dropping B before A while A is collapsed keeps A's second slot; loaded again, A comes back together.
  const auto after = MergeSpaceRowKeys(unloaded, placed, Items("B/b1 A"));
  CHECK_EQ(KeysText(after), "B/b1 A/a2 A/a1");
  CHECK_EQ(RowText(BuildSpaceRow(unloaded, after)), "B/b1 A");
  CHECK_EQ(RowText(BuildSpaceRow(loaded, after)), "B/b1 A/a1 A/a2");
  // Without any move the collapsed Profile's slots stay where they were: back in place on load.
  const auto same = MergeSpaceRowKeys(unloaded, placed, BuildSpaceRow(unloaded, placed));
  CHECK_EQ(KeysText(same), "A/a1 B/b1 A/a2");
  CHECK_EQ(RowText(BuildSpaceRow(loaded, same)), "A/a1 B/b1 A/a2");
  // Dragging the collapsed Profile's icon takes all of its slots to the new place, in order.
  const auto carried = MergeSpaceRowKeys(unloaded, placed, Items("B/b1 A"), "A");
  CHECK_EQ(KeysText(carried), "B/b1 A/a1 A/a2");
  CHECK_EQ(RowText(BuildSpaceRow(loaded, carried)), "B/b1 A/a1 A/a2");
  // A collapsed Profile with no key yet gets its own.
  CHECK_EQ(KeysText(MergeSpaceRowKeys(three, {}, Items("C A/a1 B/b1 D/d1"))), "C A/a1 B/b1 D/d1");
  // A Profile that has gone takes its keys.
  CHECK_EQ(KeysText(crescent::PruneSpaceRowProfile({"A/a1", "B/b1", "A/a2", "A"}, "A")), "B/b1");
  // Where a moved Space goes among the destination's Spaces comes from the SHOWN row (a bare Profile
  // key stands for all of its Spaces): saved `B, X/x, A/a` shows B/b X/x A/a.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a"}), Expanded("B", {"b"}), Expanded("X", {"x"})};
    const auto shown = BuildSpaceRow(world, {"B", "X/x", "A/a"});
    CHECK_EQ(RowText(shown), "B/b X/x A/a");
    CHECK_EQ(crescent::AdoptedSpacePlace(shown, {"A", "a"}, "B", 1), 1u);
    CHECK_EQ(crescent::AdoptedSpacePlace(BuildSpaceRow(world, {"A/a", "X/x", "B/b"}), {"A", "a"}, "B", 1), 0u);
    CHECK_EQ(crescent::AdoptedSpacePlace(shown, {"Q", "q"}, "B", 1), 1u);  // not shown: appended
  }
  // The hidden slot of a Profile follows the icon it followed in the ORIGINAL registry, though the drop
  // reorders the dragged Profile's own: `H/1 A/1 H/2 X/x A/2`, A/2 dragged first.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a1", "a2"}), Collapsed("H"), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"H/1", "A/a1", "H/2", "X/x", "A/a2"};
    const auto row = BuildSpaceRow(world, saved);
    CHECK_EQ(RowText(row), "H A/a1 X/x A/a2");
    const auto plan = crescent::PlanSpaceRowDrop(world, saved, row, row, 3, 0);
    CHECK(plan && plan->registry);
    CHECK_EQ(KeysText(plan->keys), "A/a2 H/1 A/a1 H/2 X/x");
    auto expanded = world;
    expanded[0].spaces = {"a2", "a1"};
    expanded[1] = Expanded("H", {"1", "2"});
    CHECK_EQ(RowText(BuildSpaceRow(expanded, plan->keys)), "A/a2 H/1 A/a1 H/2 X/x");
  }
  // Only the hidden slot that breaks the drop moves: `G/1 H/1 X/x G/2 A/a H/2`, G and H collapsed,
  // A/a dragged first. H/2 would come before H/1; G/2 stays after X/x.
  {
    const std::vector<SpaceRowProfile> world = {Collapsed("G"), Collapsed("H"), Expanded("A", {"a"}), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"G/1", "H/1", "X/x", "G/2", "A/a", "H/2"};
    const auto row = BuildSpaceRow(world, saved);
    CHECK_EQ(RowText(row), "G H X/x A/a");
    const auto plan = crescent::PlanSpaceRowDrop(world, saved, row, row, 3, 0);
    CHECK(plan);
    CHECK_EQ(KeysText(plan->keys), "A/a G/1 H/1 H/2 X/x G/2");
    auto expanded = world;
    expanded[0] = Expanded("G", {"1", "2"});
    expanded[1] = Expanded("H", {"1", "2"});
    CHECK_EQ(RowText(BuildSpaceRow(expanded, plan->keys)), "A/a G/1 H/1 H/2 X/x G/2");
  }
  // Move to Profile keeps the Space's place in the saved row once, when the move has succeeded (FinishMoveRow). `Move` runs it as production does: the row captured in memory when the move starts is PreMoveRow of the
  // keys at the start; `current` are the keys when it ends (what a drag meanwhile left, or the start's).
  struct MoveResult {
    std::vector<std::string> keys;
    std::string row;
    std::vector<SpaceRowItem> items;
  };
  const auto move = [&](const std::vector<SpaceRowProfile>& world, const std::vector<std::string>& saved, const SpaceRowItem& from,
                        const std::string& destination, const std::string& moved_id,
                        const std::vector<std::string>* current_at_end) {
    const auto shown = BuildSpaceRow(world, saved);
    const auto pre_row = crescent::PreMoveRow(world, saved, from);
    CHECK(pre_row || saved.empty());
    size_t dest_count = 0;
    for (const auto& profile : world) if (profile.profile == destination) dest_count = profile.spaces.size();
    const size_t place = crescent::AdoptedSpacePlace(shown, from, destination, dest_count);
    auto final_world = world;
    std::vector<std::string> dest_ids;
    for (auto& profile : final_world) {
      if (profile.profile == from.profile) {
        std::erase(profile.spaces, from.space);
        if (profile.spaces.empty()) {profile.spaces = {"home"};profile.collapsed = false;}  // a fresh Home, as production makes
      }
      if (profile.profile == destination) {
        profile.spaces.insert(profile.spaces.begin() + static_cast<std::ptrdiff_t>(std::min(place, profile.spaces.size())), moved_id);
        profile.collapsed = false;
        dest_ids = profile.spaces;
      }
    }
    const auto keys = crescent::FinishMoveRow(saved, pre_row.value_or(std::vector<std::string>()), current_at_end ? *current_at_end : saved,
                                              crescent::SpaceRowKey(from), destination + "/" + moved_id, destination, dest_ids);
    // Run again: the same keys.
    CHECK_EQ(KeysText(crescent::FinishMoveRow(saved, pre_row.value_or(std::vector<std::string>()), keys, crescent::SpaceRowKey(from),
                                              destination + "/" + moved_id, destination, dest_ids)), KeysText(keys));
    const auto items = BuildSpaceRow(final_world, keys);
    return MoveResult{keys, RowText(items), items};
  };
  // Saved `B, X/x, A/a, A/z`, B holds b and c: the move succeeds and the Space keeps its place in the row.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a", "z"}), Expanded("B", {"b", "c"}), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"B", "X/x", "A/a", "A/z"};
    CHECK_EQ(RowText(BuildSpaceRow(world, saved)), "B/b B/c X/x A/a A/z");
    const auto result = move(world, saved, {"A", "a"}, "B", "a2", nullptr);
    CHECK_EQ(result.row, "B/b B/c X/x B/a2 A/z");
    CHECK_EQ(KeysText(result.keys), "B/b B/c X/x B/a2 A/z");
    CHECK(!crescent::PreMoveRow(world, {}, {"A", "a"}));  // the natural order: nothing to keep
  }
  // `A, X/x` (a bare A, showing A/a A/z X/x B), B a new empty Profile: a goes where A/a showed, no B placeholder.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a", "z"}), Collapsed("B"), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"A", "X/x"};
    CHECK_EQ(RowText(BuildSpaceRow(world, saved)), "A/a A/z X/x B");
    const auto result = move(world, saved, {"A", "a"}, "B", "a2", nullptr);
    CHECK_EQ(result.row, "B/a2 A/z X/x");
    CHECK_EQ(KeysText(result.keys), "B/a2 A/z X/x");
  }
  // H collapsed, saved `H/1 A/a H/2 X/x B/b A/z`: when H expands, H/2 comes after the moved Space.
  {
    const std::vector<SpaceRowProfile> world = {Collapsed("H"), Expanded("A", {"a", "z"}), Expanded("X", {"x"}), Expanded("B", {"b"})};
    const std::vector<std::string> saved = {"H/1", "A/a", "H/2", "X/x", "B/b", "A/z"};
    const auto result = move(world, saved, {"A", "a"}, "B", "a2", nullptr);
    CHECK_EQ(result.row, "H B/a2 X/x B/b A/z");
    CHECK_EQ(KeysText(result.keys), "H/1 B/a2 H/2 X/x B/b A/z");
    const std::vector<SpaceRowProfile> expanded = {Expanded("H", {"1", "2"}), Expanded("A", {"z"}), Expanded("X", {"x"}), Expanded("B", {"a2", "b"})};
    CHECK_EQ(RowText(BuildSpaceRow(expanded, result.keys)), "H/1 B/a2 H/2 X/x B/b A/z");
  }
  // A drag in another window while the move is pending (X/x ahead of B/b): the final row keeps it.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a", "z"}), Expanded("B", {"b"}), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"A/a", "B/b", "X/x", "A/z"};
    const std::vector<std::string> dragged = {"A/a", "X/x", "B/b", "A/z"};
    const auto result = move(world, saved, {"A", "a"}, "B", "a2", &dragged);
    CHECK_EQ(result.row, "B/a2 X/x B/b A/z");
  }
  // And a drag that left a bare destination key: it is spelled out so it does not reorder the destination's Spaces.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a", "z"}), Expanded("B", {"b", "c"}), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"B", "X/x", "A/a", "A/z"};
    const std::vector<std::string> dragged = {"B", "A/a", "X/x", "A/z"};
    const auto result = move(world, saved, {"A", "a"}, "B", "a2", &dragged);
    CHECK_EQ(result.row, "B/b B/c B/a2 X/x A/z");
  }
  // A fresh Home between two icons of the same Profile: S's only Space s leaves; D shows d1, Home, d2.
  {
    const std::vector<SpaceRowProfile> world = {Expanded("D", {"d1", "d2"}), Expanded("S", {"s"}), Expanded("Q", {"q"})};
    const std::vector<std::string> saved = {"D/d1", "S/s", "D/d2", "Q/q"};
    // The saved keys a drag meanwhile changed to (S's bare key now holds a slot, the moving Space's key is after d2).
    const std::vector<std::string> dragged = {"D/d1", "S", "D/d2", "S/s", "Q/q"};
    const auto result = move(world, saved, {"S", "s"}, "Q", "s2", &dragged);
    CHECK_EQ(result.row, "D/d1 S/home D/d2 Q/s2 Q/q");
  }
  // Every eligible move returns keys (none is skipped), none moves another Space, and the moved one stays where it showed;
  // a Profile's last Space leaving makes a fresh Home in the source, after everything.
  {
    const std::vector<std::vector<SpaceRowProfile>> worlds = {
        {Expanded("A", {"a", "z"}), Expanded("B", {"b", "c"}), Expanded("X", {"x"})},
        {Expanded("A", {"a1", "a2", "a3"}), Collapsed("H"), Expanded("B", {"b1"}), Expanded("X", {"x"})},
        {Collapsed("H"), Expanded("A", {"a"}), Expanded("B", {"b1", "b2"}), Collapsed("G")}};
    const std::vector<std::vector<std::string>> lists = {
        {"B", "X/x", "A/a", "A/z"}, {"A/a", "B/b", "X/x", "A/z", "B/c"}, {"X/x", "A/a1", "H/1", "B/b1", "A/a2", "A/a3", "H/2"},
        {"H/1", "B/b2", "A/a", "G/1", "B/b1", "H/2"}, {"A", "B", "X"}, {"B/b1", "A/a", "B"}, {"A", "X/x"}, {"G/1", "A/a", "B/b2", "G/2"}};
    size_t moves = 0;
    for (const auto& world : worlds) {
      for (const auto& saved : lists) {
        const auto shown = BuildSpaceRow(world, saved);
        for (const auto& item : shown) {
          if (item.space.empty()) continue;
          for (const auto& destination : world) {
            if (destination.profile == item.profile) continue;
            if (destination.collapsed && destination.profile != "B" && destination.profile != "G" && destination.profile != "H") continue;
            const auto result = move(world, saved, item, destination.profile, item.space + "m", nullptr);
            std::vector<SpaceRowItem> expected = shown;
            *std::ranges::find(expected, item) = {destination.profile, item.space + "m"};
            // The source's last Space leaving makes a fresh Home there: it is in the row exactly once, after everything
            // when the keys name no slot of the source, and at the source's first slot when they do.
            const bool emptied = std::ranges::find(world, item.profile, &SpaceRowProfile::profile)->spaces.size() == 1;
            size_t homes = 0, home_at = 0;
            std::vector<SpaceRowItem> got;
            for (size_t at = 0; at < result.items.size(); ++at) {
              if (result.items[at].space == "home") {++homes;home_at = at;continue;}
              got.push_back(result.items[at]);
            }
            CHECK_EQ(homes, emptied ? 1u : 0u);
            if (emptied) {
              size_t source_slot = result.keys.size();
              for (size_t k = 0; k < result.keys.size(); ++k) {
                const auto parsed = crescent::ParseSpaceRowKey(result.keys[k]);
                if (parsed && parsed->profile == item.profile) {source_slot = k;break;}
              }
              if (source_slot == result.keys.size()) {
                CHECK_EQ(home_at, result.items.size() - 1);
              } else {
                // The source's slot survives: the fresh Home takes it. Every Profile whose first key comes before that slot shows
                // its first icon before Home; every one whose first key comes after shows it after. (Home first, or last, fails.)
                std::map<std::string, size_t> first_key;
                for (size_t k = 0; k < result.keys.size(); ++k) {
                  const auto parsed = crescent::ParseSpaceRowKey(result.keys[k]);
                  if (parsed) first_key.emplace(parsed->profile, k);
                }
                for (const auto& [name, key_at] : first_key) {
                  if (name == item.profile) continue;
                  const auto shown_at = std::ranges::find(result.items, name, &SpaceRowItem::profile);
                  if (shown_at == result.items.end()) continue;  // (a Profile whose keys name Spaces it does not have shows none)
                  const size_t index = static_cast<size_t>(shown_at - result.items.begin());
                  if (key_at < source_slot) CHECK(index < home_at);
                  else CHECK(index > home_at);
                }
              }
            }
            // The destination's icon alone (an empty or not loaded Profile showed one) is replaced by the Space.
            std::erase_if(expected, [&](const SpaceRowItem& entry) { return entry.space.empty() && entry.profile == destination.profile; });
            CHECK_EQ(RowText(got), RowText(expected));
            ++moves;
          }
        }
      }
    }
    CHECK(moves > 60);
  }
  // Each visible icon exactly once, whatever the saved list holds.
  for (const auto& saved : std::vector<std::vector<std::string>>{{}, {"A/a1", "A/a1"}, {"B/b1", "A"}, bad, {"A/a2", "B/b1", "A/a0", "A/a1", "C"}}) {
    CheckOnce(two, saved);
    CheckOnce(synced, saved);
    CheckOnce(unloaded, saved);
    CheckOnce(three, saved);
  }
  // Only the dragged Profile's own order can change a registry: moving B's one icon among A's changes
  // nothing of A's, and a Space moved past its own Profile's others changes only its place among them.
  const auto start = Items("A/a1 B/b1 A/a2");
  CHECK_EQ(crescent::PlaceInProfile(start, 1), 0u);
  CHECK_EQ(crescent::PlaceInProfile(crescent::MoveInSpaceRow(start, 1, 0), 0), 0u);
  CHECK_EQ(crescent::PlaceInProfile(crescent::MoveInSpaceRow(start, 1, 2), 2), 0u);
  CHECK_EQ(crescent::PlaceInProfile(start, 2), 1u);
  CHECK_EQ(crescent::PlaceInProfile(crescent::MoveInSpaceRow(start, 2, 0), 0), 0u);
  CHECK_EQ(crescent::PlaceInProfile(crescent::MoveInSpaceRow(start, 2, 1), 1), 1u);  // past B only: still A's second
  // A drop is stale when the row is not the one the drag was over (a sync, another window).
  const std::string shown = RowText(BuildSpaceRow(two, {}));
  CHECK_EQ(shown, RowText(BuildSpaceRow(two, {})));
  CHECK(shown != RowText(BuildSpaceRow(synced, {})));
  // Dropping X to the front while a collapsed Profile's hidden slot sits after it must give exactly
  // the dropped order (the hidden slot may not take the Profile's icon with it past B).
  {
    const std::vector<SpaceRowProfile> hidden = {Collapsed("A"), Expanded("B", {"b"}), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"B/b", "A/1", "X/x", "A/2"};
    const auto row = BuildSpaceRow(hidden, saved);
    CHECK_EQ(RowText(row), "B/b A X/x");
    const auto plan = crescent::PlanSpaceRowDrop(hidden, saved, row, row, 2, 0);
    CHECK(plan);
    CHECK_EQ(RowText(BuildSpaceRow(hidden, plan->keys)), "X/x B/b A");
    CHECK(!plan->registry);
  }
  // Dragging A's second Space to the front changes A's own order: the other hidden slots stay put
  // (H's second slot stays after X; it is not pulled up beside H's first).
  {
    const std::vector<SpaceRowProfile> world = {Expanded("A", {"a1", "a2"}), Collapsed("H"), Expanded("X", {"x"})};
    const std::vector<std::string> saved = {"A/a1", "H/1", "A/a2", "X/x", "H/2"};
    const auto row = BuildSpaceRow(world, saved);
    CHECK_EQ(RowText(row), "A/a1 H A/a2 X/x");
    const auto plan = crescent::PlanSpaceRowDrop(world, saved, row, row, 2, 0);
    CHECK(plan && plan->registry);
    CHECK_EQ(KeysText(plan->keys), "A/a2 A/a1 H/1 X/x H/2");
    // Once H loads (its slots: 1 and 2 both belong to it), X still comes before H's second place.
    auto later = world;
    later[0].spaces = {"a2", "a1"};
    later[1] = Expanded("H", {"h1", "h2"});
    CHECK_EQ(RowText(BuildSpaceRow(later, {"A/a2", "A/a1", "H/h1", "X/x", "H/h2"})), "A/a2 A/a1 H/h1 X/x H/h2");
  }
  // For every drop of every icon, rebuilding the saved list gives the dropped order; only the dragged
  // Profile's registry would change, and only when it passed its own Spaces.
  {
    const std::vector<std::vector<SpaceRowProfile>> worlds = {
        {Expanded("A", {"a1", "a2"}), Expanded("B", {"b1"}), Expanded("C", {"c1", "c2", "c3"})},
        {Collapsed("A"), Expanded("B", {"b"}), Expanded("X", {"x"})},
        {Expanded("A", {"a1", "a2"}), Collapsed("B"), Expanded("C", {"c1"}), Collapsed("D")},
        {Collapsed("A"), Collapsed("B"), Collapsed("C")}};
    const std::vector<std::vector<std::string>> lists = {
        {}, {"B/b", "A/1", "X/x", "A/2"}, {"A/a1", "B/b1", "A/a2", "C/c1", "B", "C/c2"}, {"C/c3", "A", "B/b1", "C/c1", "A/a2", "D/q", "B/z"},
        {"D", "C/c1", "A/a1", "A/a2", "B/b1", "B/b2"}, {"X/x", "B/b", "A/1", "X/y", "A/2", "B/c"},
        {"B/b1", "B/b2", "A/a1", "B/b3", "D/d1", "A/a2", "D/d2"}, {"D/d1", "B/b1", "D/d2", "A/a1", "B/b2", "A/a2", "D/d3"}};
    size_t drops = 0;
    for (const auto& world : worlds) {
      for (const auto& saved : lists) {
        const auto row = BuildSpaceRow(world, saved);
        CheckOnce(world, saved);
        for (size_t from = 0; from < row.size(); ++from) {
          for (size_t to = 0; to < row.size(); ++to) {
            const auto plan = crescent::PlanSpaceRowDrop(world, saved, row, row, from, to);
            CHECK(plan);
            const auto dropped = crescent::MoveInSpaceRow(row, from, to);
            auto changed = world;
            if (plan->registry) {
              // Only the dragged Profile's registry changes: that Space goes to that place among its own.
              CHECK_EQ(plan->registry_profile, row[from].profile);
              CHECK_EQ(plan->registry_space, row[from].space);
              for (auto& profile : changed) {
                if (profile.profile != plan->registry_profile) continue;
                std::erase(profile.spaces, plan->registry_space);
                profile.spaces.insert(profile.spaces.begin() + static_cast<std::ptrdiff_t>(plan->registry_place), plan->registry_space);
              }
            }
            CHECK_EQ(RowText(BuildSpaceRow(changed, plan->keys)), RowText(dropped));
            CheckOnce(changed, plan->keys);
            // Every collapsed Profile, expanded after the drop (its Spaces are what the saved list holds
            // for it): the other icons keep the dropped order, and its first Space shows where its icon was.
            for (size_t p = 0; p < changed.size(); ++p) {
              if (!changed[p].collapsed) continue;
              std::vector<std::string> ids;
              for (const auto& key : saved) {
                const auto item = crescent::ParseSpaceRowKey(key);
                if (item && item->profile == changed[p].profile && !item->space.empty() && std::ranges::find(ids, item->space) == ids.end())
                  ids.push_back(item->space);
              }
              // Its own registry in the fixture: the Spaces its keys name, and one the keys do not know
              // (a Profile with no key of its own, or only stale ones, expands too).
              ids.push_back("n1");
              auto expanded = changed;
              expanded[p] = Expanded(changed[p].profile, ids);
              const auto big = BuildSpaceRow(expanded, plan->keys);
              std::vector<SpaceRowItem> others, dropped_others;
              for (const auto& item : big) if (item.profile != changed[p].profile) others.push_back(item);
              size_t icon_at = 0, first_at = 0, seen = 0;
              for (const auto& item : dropped) {
                if (item.profile == changed[p].profile) icon_at = seen;
                else {dropped_others.push_back(item);++seen;}
              }
              seen = 0;
              bool found = false;
              for (const auto& item : big) {
                if (item.profile == changed[p].profile) {if (!found) first_at = seen;found = true;}
                else ++seen;
              }
              CHECK_EQ(RowText(others), RowText(dropped_others));
              CHECK_EQ(first_at, icon_at);
            }
            ++drops;
          }
        }
      }
    }
    CHECK(drops > 300);
  }
  // A stale drop writes nothing: the row is not the one the drag was over, or a place is out of range.
  {
    const std::vector<SpaceRowProfile> now = {Expanded("A", {"a1", "a2"}), Expanded("B", {"b1"})};
    const std::vector<SpaceRowProfile> later = {Expanded("A", {"a0", "a1", "a2"}), Expanded("B", {"b1"})};
    const auto seen = BuildSpaceRow(now, {});
    CHECK(!crescent::PlanSpaceRowDrop(later, {}, seen, BuildSpaceRow(later, {}), 0, 1));
    CHECK(!crescent::PlanSpaceRowDrop(now, {}, seen, seen, 0, 3));
    CHECK(!crescent::PlanSpaceRowDrop(now, {}, seen, seen, 7, 0));
    // B's one icon across A's: Local State only. A's second Space to the front: A's registry, place 0.
    const auto across = crescent::PlanSpaceRowDrop(now, {}, seen, seen, 2, 0);
    CHECK(across && !across->registry);
    CHECK_EQ(KeysText(across->keys), "B/b1 A/a1 A/a2");
    const auto within = crescent::PlanSpaceRowDrop(now, {}, seen, seen, 1, 0);
    CHECK(within && within->registry);
    CHECK_EQ(within->registry_place, 0u);
    CHECK_EQ(within->registry_space, "a2");
  }
  // Go to Space N picks the Nth icon of the whole row, whichever Profile it is of.
  {
    const auto row = crescent::MoveInSpaceRow(BuildSpaceRow(five, {}), 4, 0);  // Profile 4, Default, Profile 1, ...
    CHECK_EQ(*crescent::GoToSpacePick(row.size(), 0), 0u);
    CHECK_EQ(crescent::SpaceRowKey(row[*crescent::GoToSpacePick(row.size(), 1)]), "Default/d");
    CHECK_EQ(crescent::SpaceRowKey(row[*crescent::GoToSpacePick(row.size(), 4)]), "Profile 3/p3");
    CHECK(!crescent::GoToSpacePick(row.size(), 5));
    CHECK(!crescent::GoToSpacePick(row.size(), -1));
    CHECK_EQ(crescent::GoToSpaceOffsetFor(row, {"Profile 4", "p4"}, 8), 0);
    CHECK_EQ(crescent::GoToSpaceOffsetFor(row, {"Profile 3", "p3"}, 8), 4);
    CHECK_EQ(crescent::GoToSpaceOffsetFor(row, {"Profile 3", "p3"}, 3), -1);  // past the ninth key
    CHECK_EQ(crescent::GoToSpaceOffsetFor(row, {"Nobody", "p3"}, 8), -1);
  }
  // A Profile that is not loaded shows its own emoji, or else its first Space's icon (sync writes no emoji).
  {
    CHECK(crescent::SavedProfileIconFromPreferences(R"({"crescent":{"profile_emoji":"🚀"}})") == u"🚀");
    CHECK(crescent::SavedProfileIconFromPreferences(R"({"crescent":{"workspace_registry":{"spaces":[{"id":"a","name":"n","icon":"🏠"},{"id":"b","name":"m","icon":"🎮"}]}}})") == u"🏠");
    CHECK(crescent::SavedProfileIconFromPreferences(R"({"crescent":{"profile_emoji":"abc","workspace_registry":{"spaces":[{"id":"a","name":"n","icon":"🏠"}]}}})") == u"🏠");
    CHECK(crescent::SavedProfileIconFromPreferences(R"({"crescent":{"profile_emoji":"🚀","workspace_registry":{"spaces":[{"id":"a","name":"n","icon":"🏠"}]}}})") == u"🚀");
    CHECK(crescent::SavedProfileIconFromPreferences(R"({"crescent":{"workspace_registry":{"spaces":[{"id":"a","name":"n"},{"id":"b","name":"m","icon":"🎮"}]}}})").empty());
    CHECK(crescent::SavedProfileIconFromPreferences("not json").empty());
    CHECK(crescent::SavedProfileIconFromPreferences("{}").empty());
  }
  std::cout << "SAVED_PROFILE_ICON_PASS\n";
  std::cout << "SPACE_ROW_ORDER_PASS\n";
}

// The Spaces page: as wide as its cards, cards shrink before the board scrolls.
void SpacesPageWidth() {
  using crescent::SpacesPageFit;
  // Four cards at full size need 1210: rail 112, gap 8, insets 24, 4 x 240, 4 x 18 and the + 34.
  const auto natural = SpacesPageFit(4, 0);
  CHECK_EQ(natural.panel, 1210);
  CHECK_EQ(natural.card, 240);
  CHECK(!natural.scrolls);
  CHECK_EQ(SpacesPageFit(4, 5000).panel, 1210);
  CHECK_EQ(SpacesPageFit(4, 1210).card, 240);
  CHECK_EQ(SpacesPageFit(1, 0).panel, 436);
  CHECK_EQ(SpacesPageFit(0, 0).panel, 196);
  CHECK_EQ(SpacesPageFit(0, 100).panel, 196);
  // A 1440 wide window gives the page 1120 (the web page keeps 320): cards of about 217, no scrolling.
  CHECK_EQ(crescent::SpacesPageMinimumWidth(), 380);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 1440, 0, 380), 1120);
  const auto wide = SpacesPageFit(4, 1120);
  CHECK_EQ(wide.card, 217);
  CHECK(!wide.scrolls);
  CHECK(wide.panel <= 1120 && wide.panel >= 1120 - 3);
  // Cards shrink to 184 before the board scrolls; below that they scroll and the page keeps the allocation.
  CHECK_EQ(SpacesPageFit(4, 986).card, 184);
  CHECK(!SpacesPageFit(4, 986).scrolls);
  CHECK_EQ(SpacesPageFit(4, 986).panel, 986);
  CHECK(SpacesPageFit(4, 985).scrolls);
  CHECK_EQ(SpacesPageFit(4, 985).card, 184);
  CHECK_EQ(SpacesPageFit(4, 985).panel, 985);
  CHECK(SpacesPageFit(4, 600).scrolls);
  CHECK_EQ(SpacesPageFit(4, 600).panel, 600);
  // Many Spaces: the page is limited by the window, never by the cards.
  CHECK(SpacesPageFit(9, 1120).scrolls);
  // The web page keeps 320 in a window of any width; a narrow window keeps the page at its own
  // minimum (rail, one small card and the +), not at the Library's old 400.
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 2000, 0, 380), 1146);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 1000, 0, 380), 680);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 700, 0, 380), 380);  // exactly what a 700 client leaves beside 320
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 720, 0, 380), 400);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 300, 0, 380), 380);
  CHECK_EQ(crescent::SpacesPageAllocation(420, 1000, 0, 380), 420);
  // What the layout keeps for the toolbar and the caption buttons counts as well: the larger wins.
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 1000, 500, 380), 500);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 1000, 300, 380), 680);
  CHECK_EQ(crescent::SpacesPageAllocation(1146, 700, 450, 380), 380);
  // A floating or hidden sidebar's card keeps 48 of the window, so the + stays on screen.
  CHECK_EQ(crescent::FloatingCardWidth(1146, 900), 852);
  CHECK_EQ(crescent::FloatingCardWidth(300, 900), 300);
  CHECK_EQ(crescent::FloatingCardWidth(500, 40), 0);
  std::cout << "SPACES_PAGE_WIDTH_PASS\n";
}

void SpacePager() {
  using crescent::SpacePagerOffset;
  using crescent::SpacePagerTarget;
  // One to one towards a neighbour; resisted where there is none; never past
  // a page.
  CHECK_EQ(SpacePagerOffset(120, 300, true, true), 120);
  CHECK_EQ(SpacePagerOffset(-120, 300, true, true), -120);
  CHECK_EQ(SpacePagerOffset(100, 300, false, true), 30);
  CHECK_EQ(SpacePagerOffset(-100, 300, true, false), -30);
  CHECK_EQ(SpacePagerOffset(900, 300, true, true), 300);
  CHECK_EQ(SpacePagerOffset(50, 0, true, true), 0);
  // Release: past 30% goes on (right reveals the previous Space).
  CHECK_EQ(SpacePagerTarget(100, 0, 300, true, true), -1);
  CHECK_EQ(SpacePagerTarget(-100, 0, 300, true, true), 1);
  CHECK_EQ(SpacePagerTarget(80, 0, 300, true, true), 0);
  // A flick towards a neighbour goes on early; one back towards the start
  // stays, however far.
  CHECK_EQ(SpacePagerTarget(-40, -0.8, 300, true, true), 1);
  CHECK_EQ(SpacePagerTarget(-10, -0.8, 300, true, true), 0);  // Too short.
  CHECK_EQ(SpacePagerTarget(-200, 0.8, 300, true, true), 0);
  // No neighbour that way: back.
  CHECK_EQ(SpacePagerTarget(30, 0.9, 300, false, true), 0);
  CHECK_EQ(SpacePagerTarget(0, 1, 300, true, true), 0);
  // Wrap from the last stop to the first only past two stops.
  CHECK(crescent::NextSpaceStop(2, 1, 3) == 0);
  CHECK(crescent::NextSpaceStop(0, -1, 3) == 2);
  CHECK(crescent::NextSpaceStop(1, 1, 3) == 2);
  CHECK(!crescent::NextSpaceStop(1, 1, 2).has_value());
  CHECK(!crescent::NextSpaceStop(0, -1, 2).has_value());
  CHECK(crescent::NextSpaceStop(0, 1, 2) == 1);
  CHECK(!crescent::NextSpaceStop(-1, 1, 3).has_value());
  CHECK(!crescent::NextSpaceStop(0, 0, 3).has_value());
  // 320 ms a page, at least a quarter of that.
  CHECK_EQ(crescent::SpacePagerDuration(0, 300, 300), base::Milliseconds(320));
  CHECK_EQ(crescent::SpacePagerDuration(150, 300, 300), base::Milliseconds(160));
  CHECK_EQ(crescent::SpacePagerDuration(290, 300, 300), base::Milliseconds(80));
  CHECK_EQ(crescent::SpacePagerDuration(0, 900, 300), base::Milliseconds(320));

  // Windows' wheel messages. A tilt wheel's tick is one step, and what follows it at once (the wheel held) does nothing.
  using crescent::SpaceWheelUse;
  crescent::SpaceWheelGesture wheel;
  auto result = wheel.Add(120, 0, 1000);
  CHECK(result.use == SpaceWheelUse::kNotch && result.direction == 1);
  CHECK(wheel.Add(120, 0, 1100).use == SpaceWheelUse::kTake);
  result = wheel.Add(-240, 0, 1150);  // Turned back: back.
  CHECK(result.use == SpaceWheelUse::kNotch && result.direction == -1);
  CHECK(wheel.Add(0, -12, 1160).use == SpaceWheelUse::kLeave);  // Its vertical turn scrolls at once, however fine.
  result = wheel.Add(-120, 0, 1400);  // After a pause, a new gesture.
  CHECK(result.use == SpaceWheelUse::kNotch && result.direction == -1);
  // A vertical wheel is left alone, and so is what comes on its heels.
  wheel.Reset();
  CHECK(wheel.Add(0, -120, 2000).use == SpaceWheelUse::kLeave);
  CHECK(wheel.Add(120, 0, 2050).use == SpaceWheelUse::kLeave);
  CHECK(wheel.Add(0, -12, 2500).use == SpaceWheelUse::kLeave);
  // A touchpad: small messages, one axis each. The lists follow once enough has moved sideways, the way the fingers go
  // (a scroll to the left, negative, is the fingers going right: towards the previous Space).
  wheel.Reset();
  CHECK(wheel.Add(-12, 0, 3000).use == SpaceWheelUse::kTake);
  CHECK(!wheel.following());
  CHECK(wheel.Add(0, 4, 3008).use == SpaceWheelUse::kLeave);
  result = wheel.Add(-24, 0, 3016);
  CHECK(result.use == SpaceWheelUse::kFollow && wheel.following());
  CHECK_EQ(result.travel, 30);
  result = wheel.Add(12, 0, 3024);  // Back again: the lists follow back.
  CHECK_EQ(result.travel, 20);
  result = wheel.Add(0, 30, 3032);  // A vertical wobble while following is the swipe's too.
  CHECK(result.use == SpaceWheelUse::kFollow);
  CHECK_EQ(result.travel, 20);
  CHECK(wheel.Add(0, 0, 3040).use == SpaceWheelUse::kTake);
  // Diagonal movement is not a swipe: a gesture that is not clearly sideways scrolls the list until a pause.
  wheel.Reset();
  CHECK(wheel.Add(20, 0, 4000).use == SpaceWheelUse::kTake);
  CHECK(wheel.Add(0, -16, 4008).use == SpaceWheelUse::kLeave);
  CHECK(wheel.Add(300, 0, 4016).use == SpaceWheelUse::kLeave);
  CHECK(wheel.Add(30, 0, 4300).use == SpaceWheelUse::kFollow);
  // Momentum goes on after the step, with no mark of its own: all of it is taken and does nothing, a little vertical drift
  // included, until a pause.
  wheel.Spend(5000);
  for (int time = 5008; time < 6000; time += 16) {
    CHECK(wheel.Add(-30, 0, time).use == SpaceWheelUse::kTake);
    CHECK(wheel.Add(0, 6, time).use == SpaceWheelUse::kTake);
  }
  CHECK(wheel.Add(-30, 0, 6300).use == SpaceWheelUse::kFollow);
  // A vertical scroll that starts before the momentum ends becomes a scroll of its own.
  wheel.Spend(7000);
  CHECK(wheel.Add(0, -40, 7010).use == SpaceWheelUse::kTake);
  CHECK(wheel.Add(0, -40, 7020).use == SpaceWheelUse::kTake);
  CHECK(wheel.Add(0, -40, 7030).use == SpaceWheelUse::kLeave);
  CHECK(wheel.Add(-120, 0, 7040).use == SpaceWheelUse::kLeave);
  // Nothing to swipe to: left alone.
  wheel.Reset();
  CHECK(wheel.Add(-40, 0, 8000).use == SpaceWheelUse::kFollow);
  wheel.Leave();
  CHECK(wheel.Add(-40, 0, 8010).use == SpaceWheelUse::kLeave);
  CHECK(wheel.idle(8300) && !wheel.idle(8100));
  // A vertical scroll that drifts sideways a little is a scroll.
  CHECK(wheel.Add(1, 120, 9000).use == SpaceWheelUse::kLeave);
  std::cout << "SPACE_PAGER_PASS\n";
}

void DropZones() {
  using crescent::SidebarDropKind;
  using crescent::SidebarDropZone;
  const int edge = crescent::SidebarDropEdge(34);
  CHECK_EQ(edge, 8);
  // A collapsed folder (its header row) at y 100..134; an expanded one at
  // 200..336 holding a nested folder at 240..308; a Space icon in the footer.
  const std::vector<SidebarDropZone> zones = {
      {SidebarDropKind::kFolder, gfx::Rect(0, 100, 240, 34), 0, edge, "collapsed"},
      {SidebarDropKind::kFolder, gfx::Rect(0, 200, 240, 136), 0, edge, "outer"},
      {SidebarDropKind::kFolder, gfx::Rect(12, 240, 228, 68), 1, edge, "inner"},
      {SidebarDropKind::kSpace, gfx::Rect(60, 700, 28, 28), 0, 0, "beta"},
  };
  auto at = [&](int x, int y) -> std::string {
    const auto chosen = crescent::ResolveSidebarDrop(zones, gfx::Point(x, y));
    return chosen ? zones[*chosen].id : std::string();
  };
  // A collapsed folder nests in its middle half; its edges still reorder.
  CHECK_EQ(at(50, 117), "collapsed");
  CHECK_EQ(at(50, 108), "collapsed");
  CHECK_EQ(at(50, 107), "");
  CHECK_EQ(at(50, 126), "");
  CHECK_EQ(at(50, 101), "");
  // The innermost folder wins; its own edge band falls back to its parent.
  CHECK_EQ(at(50, 270), "inner");
  CHECK_EQ(at(50, 245), "outer");
  CHECK_EQ(at(50, 210), "outer");
  CHECK_EQ(at(50, 330), "");
  // Space icons have no band, and outrank folders.
  CHECK_EQ(at(61, 701), "beta");
  std::vector<SidebarDropZone> overlap = zones;
  overlap.push_back({SidebarDropKind::kSpace, gfx::Rect(0, 260, 240, 20), 0, 0, "gamma"});
  CHECK_EQ(overlap[*crescent::ResolveSidebarDrop(overlap, gfx::Point(50, 270))].id, "gamma");
  // Same kind and depth: the smaller zone.
  const std::vector<SidebarDropZone> twins = {
      {SidebarDropKind::kFolder, gfx::Rect(0, 0, 200, 200), 0, 0, "big"},
      {SidebarDropKind::kFolder, gfx::Rect(0, 0, 100, 100), 0, 0, "small"},
  };
  CHECK_EQ(twins[*crescent::ResolveSidebarDrop(twins, gfx::Point(50, 50))].id, "small");
  // Zones without an id, and empty ones, never take a drop.
  const std::vector<SidebarDropZone> blank = {
      {SidebarDropKind::kFolder, gfx::Rect(0, 0, 100, 100), 0, 0, ""},
      {SidebarDropKind::kSpace, gfx::Rect(0, 0, 0, 0), 0, 0, "zero"},
  };
  CHECK(!crescent::ResolveSidebarDrop(blank, gfx::Point(10, 10)));
  CHECK(!crescent::ResolveSidebarDrop({}, gfx::Point(10, 10)));
  // A band never eats more than a quarter of a short zone from each side.
  const SidebarDropZone short_zone{SidebarDropKind::kFolder, gfx::Rect(0, 0, 100, 8), 0, 30, "short"};
  CHECK(crescent::SidebarDropZoneContains(short_zone, gfx::Point(5, 4)));
  CHECK(!crescent::SidebarDropZoneContains(short_zone, gfx::Point(5, 1)));
  // A page's row (a drop onto its middle joins the dragged page to it; a full
  // split takes nothing) ranks with folders: inside an open folder it is a
  // level deeper, so its middle wins; its edge bands fall to the folder. A
  // Space icon still beats both.
  {
    using crescent::SidebarDropKind;
    const std::vector<crescent::SidebarDropZone> ranked = {
        {SidebarDropKind::kFolder, gfx::Rect(0, 0, 240, 200), 0, 8, "folder"},
        {SidebarDropKind::kJoin, gfx::Rect(0, 72, 240, 34), 1, 8, "row"},
        {SidebarDropKind::kFull, gfx::Rect(0, 110, 240, 34), 1, 8, "full"},
        {SidebarDropKind::kSpace, gfx::Rect(0, 150, 40, 40), 0, 0, "space"},
    };
    const auto hit = [&](int x, int y) { return ranked[*crescent::ResolveSidebarDrop(ranked, gfx::Point(x, y))].id; };
    CHECK_EQ(hit(100, 89), "row");
    CHECK_EQ(hit(100, 74), "folder");
    CHECK_EQ(hit(100, 104), "folder");
    CHECK_EQ(hit(100, 127), "full");
    CHECK_EQ(hit(100, 112), "folder");
    CHECK_EQ(hit(20, 170), "space");
  }
  std::cout << "DROP_ZONES_PASS\n";
}

// Which rows a dragged row may join (sidebar_row_drop.h).
void RowJoins() {
  using crescent::JoinPage;
  using crescent::RowJoin;
  using crescent::RowJoinAnswer;
  const JoinPage a{"a"}, b{"b"}, c{"c"}, d{"d"}, e{"e"};
  // One page onto a single row or a split view of two or three: it joins.
  CHECK(RowJoinAnswer({a}, {b}) == RowJoin::kYes);
  CHECK(RowJoinAnswer({a}, {b, c}) == RowJoin::kYes);
  CHECK(RowJoinAnswer({a}, {b, c, d}) == RowJoin::kYes);
  // A split view of four takes nothing more.
  CHECK(RowJoinAnswer({a}, {b, c, d, e}) == RowJoin::kFull);
  // A dragged split view never merges, onto anything, whether the drag holds
  // all its pages or one of them; nor do several rows.
  const JoinPage pane{.identity = "p", .split = true};
  CHECK(RowJoinAnswer({pane}, {c}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({pane}, {c, d, e, b}) == RowJoin::kNo);
  CHECK(!crescent::CanDragJoinRows({pane}));
  CHECK(!crescent::CanDragJoinRows({a, b}));
  CHECK(!crescent::CanDragJoinRows({}));
  CHECK(crescent::CanDragJoinRows({a}));
  // The pages of the row under the pointer may be a split view's.
  CHECK(RowJoinAnswer({a}, {pane}) == RowJoin::kYes);
  CHECK(RowJoinAnswer({a, b}, {c}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({a, b}, {c, d}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({}, {c}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({a}, {}) == RowJoin::kNo);
  // Never onto its own row, or another copy of the same pin.
  CHECK(RowJoinAnswer({a}, {a}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({a}, {b, a}) == RowJoin::kNo);
  CHECK(RowJoinAnswer({a}, {b, c, d, a}) == RowJoin::kNo);
  // Favorites, tab groups, pins being closed, other Spaces and pages with no
  // identity stay out, on either side, full or not.
  for (const JoinPage& odd : {JoinPage{.identity = "x", .favorite = true}, JoinPage{.identity = "x", .grouped = true},
                              JoinPage{.identity = "x", .in_space = false}, JoinPage{.identity = "x", .closing = true},
                              JoinPage{}}) {
    CHECK(RowJoinAnswer({odd}, {b}) == RowJoin::kNo);
    CHECK(RowJoinAnswer({a}, {odd}) == RowJoin::kNo);
    CHECK(RowJoinAnswer({a}, {b, odd}) == RowJoin::kNo);
    CHECK(RowJoinAnswer({a}, {b, c, d, odd}) == RowJoin::kNo);
  }
  // A row's bands: a quarter at the top and bottom, the middle half between.
  using crescent::RowBand;
  const gfx::Rect rect(0, 100, 240, 34);
  CHECK(crescent::RowBandAt(rect, 100) == RowBand::kTop);
  CHECK(crescent::RowBandAt(rect, 107) == RowBand::kTop);
  CHECK(crescent::RowBandAt(rect, 108) == RowBand::kMiddle);
  CHECK(crescent::RowBandAt(rect, 125) == RowBand::kMiddle);
  CHECK(crescent::RowBandAt(rect, 126) == RowBand::kBottom);
  CHECK(crescent::RowBandAt(rect, 133) == RowBand::kBottom);
  {
    // Today's rows, for the sidebar and a card alike: a row that can be joined, by its middle; its quarters and the gaps place.
    using crescent::TodayDrop;
    using crescent::TodayDropAt;
    const std::vector<gfx::Rect> today = {gfx::Rect(0, 100, 240, 34), gfx::Rect(0, 136, 240, 34), gfx::Rect(0, 172, 240, 34)};
    const auto yes = [](size_t) { return RowJoin::kYes; };
    const auto no = [](size_t) { return RowJoin::kNo; };
    CHECK((TodayDropAt(today, 90, yes) == TodayDrop{0, std::nullopt}));
    CHECK((TodayDropAt(today, 107, yes) == TodayDrop{0, std::nullopt}));  // the first row's top quarter
    CHECK(TodayDropAt(today, 108, yes).join == 0u);
    CHECK(TodayDropAt(today, 125, yes).join == 0u);
    CHECK((TodayDropAt(today, 126, yes) == TodayDrop{1, std::nullopt}));  // its bottom quarter: between the two
    CHECK((TodayDropAt(today, 135, yes) == TodayDrop{1, std::nullopt}));  // the gap
    CHECK((TodayDropAt(today, 143, yes) == TodayDrop{1, std::nullopt}));
    CHECK(TodayDropAt(today, 150, yes).join == 1u);
    CHECK((TodayDropAt(today, 163, yes) == TodayDrop{2, std::nullopt}));
    CHECK((TodayDropAt(today, 205, yes) == TodayDrop{3, std::nullopt}));
    CHECK((TodayDropAt(today, 900, yes) == TodayDrop{3, std::nullopt}));
    // A full split view is a join too (it says so), and what joins nothing has every place by the rows' halves.
    CHECK(TodayDropAt(today, 150, [](size_t) { return RowJoin::kFull; }).join == 1u);
    for (int y = 90; y < 220; ++y) CHECK((TodayDropAt(today, y, no) == TodayDrop{crescent::InsertionSlotAt(today, y), std::nullopt}));
    CHECK((TodayDropAt({}, 100, yes) == TodayDrop{0, std::nullopt}));
  }
  {
    // A folder made right below a pin, at its level ("New Folder Below").
    using crescent::SourceItem;
    const std::vector<SourceItem> list = {{"f1", true}, {"p1", false}, {"p2", false}, {"f2", true}};
    const auto below = [](const std::vector<SourceItem>& order, const std::string& pin) {
      std::string out;
      for (const auto& item : crescent::MoveInOrder(order, {"new", true}, crescent::PlaceBelow(order, "", pin))) out += item.id + " ";
      return out;
    };
    CHECK(below(list, "p1") == "f1 p1 new p2 f2 ");
    CHECK(below(list, "p2") == "f1 p1 p2 new f2 ");  // before a folder too
    CHECK(below({{"p1", false}}, "p1") == "p1 new ");
    CHECK(below(list, "gone") == "f1 p1 p2 f2 new ");
  }
  // A moving row's slot among the others: quarters and gaps reorder, a
  // middle half keeps it still (so that the row can be joined). Rows 34 tall
  // and 2 apart; a gap of one row (the dragged row's own) after the second.
  const std::vector<gfx::Rect> others = {gfx::Rect(0, 0, 240, 34), gfx::Rect(0, 36, 240, 34),
                                         gfx::Rect(0, 108, 240, 34)};
  const auto slot = [&](int y) { return crescent::RowSlotAt(others, y, /*joins=*/true); };
  CHECK(slot(-20) == 0u);
  CHECK(slot(0) == 0u);
  CHECK(slot(7) == 0u);
  CHECK(!slot(8));
  CHECK(!slot(25));
  CHECK(slot(26) == 1u);
  CHECK(slot(33) == 1u);
  CHECK(slot(35) == 1u);
  CHECK(slot(36) == 1u);
  CHECK(!slot(53));
  CHECK(slot(65) == 2u);
  CHECK(slot(90) == 2u);   // Over its own place.
  CHECK(slot(110) == 2u);
  CHECK(!slot(125));
  CHECK(slot(140) == 3u);
  CHECK(slot(400) == 3u);
  CHECK(crescent::RowSlotAt({}, 10, true) == 0u);
  // A split view's row moves by halves: it never stays for a join.
  const auto half = [&](int y) { return crescent::RowSlotAt(others, y, /*joins=*/false); };
  CHECK(half(-20) == 0u);
  CHECK(half(8) == 0u);
  CHECK(half(16) == 0u);
  CHECK(half(17) == 1u);
  CHECK(half(25) == 1u);
  CHECK(half(36) == 1u);
  CHECK(half(52) == 1u);
  CHECK(half(53) == 2u);
  CHECK(half(90) == 2u);
  CHECK(half(124) == 2u);
  CHECK(half(125) == 3u);
  CHECK(half(400) == 3u);
  // Over a folder (here at y 72..140, rows 34 tall) a moving pinned row keeps
  // still, but for the top band of its header, which places it above; the top
  // quarter of the row right under it keeps it still too.
  {
    const std::vector<crescent::SidebarFolderBlock> folders = {{gfx::Rect(0, 72, 240, 68), true, 34}};
    const std::vector<gfx::Rect> pins = {gfx::Rect(0, 36, 240, 34), gfx::Rect(0, 142, 240, 34),
                                         gfx::Rect(0, 178, 240, 34)};
    const auto still = [&](int y) { return crescent::KeepsStillOverFolder(folders, pins, y, true); };
    CHECK(!still(69));
    CHECK(!still(71));
    CHECK(!still(72));
    CHECK(!still(79));
    CHECK(still(80));
    CHECK(still(105));
    CHECK(still(139));
    CHECK(still(141));
    CHECK(still(149));   // The row under it: its top quarter.
    CHECK(!still(150));  // Its middle joins, and below it reorders.
    CHECK(!still(180));
    // A split view, which goes before a row in its top half, keeps still over
    // the whole top half of the row under the folder.
    const auto split_still = [&](int y) { return crescent::KeepsStillOverFolder(folders, pins, y, false); };
    CHECK(!split_still(79));
    CHECK(split_still(80));
    CHECK(split_still(150));
    CHECK(split_still(158));
    CHECK(!split_still(159));  // Its lower half: after that row.
    CHECK(crescent::RowSlotAt(pins, 159, false) == 2u);
    // With no row right under it (rows end above, or come far below), only the
    // folder itself.
    CHECK(!crescent::KeepsStillOverFolder(folders, {gfx::Rect(0, 36, 240, 34)}, 141, true));
    CHECK(!crescent::KeepsStillOverFolder(folders, {gfx::Rect(0, 200, 240, 34)}, 141, false));
    CHECK(crescent::KeepsStillOverFolder(folders, {}, 139, true));
    CHECK(!crescent::KeepsStillOverFolder({}, pins, 90, false));
    // The top band is a quarter of the folder's own header, whatever the rows
    // above it are: a taller split view's row first changes nothing.
    const std::vector<gfx::Rect> tall = {gfx::Rect(0, 0, 60, 70), gfx::Rect(0, 142, 60, 34)};
    CHECK(!crescent::KeepsStillOverFolder(folders, tall, 79, true));
    CHECK(crescent::KeepsStillOverFolder(folders, tall, 80, true));
    CHECK(crescent::KeepsStillOverFolder(folders, tall, 89, true));
    // A folder that doesn't hold its place before the pin under it (one never
    // moved, at the top of its Space) leaves that pin's row to reorder: a row
    // can be placed between the two.
    const std::vector<crescent::SidebarFolderBlock> loose = {{gfx::Rect(0, 72, 240, 68), false, 34}};
    CHECK(crescent::KeepsStillOverFolder(loose, pins, 139, true));
    CHECK(!crescent::KeepsStillOverFolder(loose, pins, 146, true));
    CHECK(!crescent::KeepsStillOverFolder(loose, pins, 150, false));
    CHECK(crescent::RowSlotAt(pins, 146, true) == 1u);
  }
  // The folders just before a dragged pin leave it when the pointer asks for the
  // row above them, in the top band of a header or higher, and come back when it
  // asks for the row under them again, with the pins in their first order.
  {
    using crescent::PinRowFolderStep;
    using crescent::PinRowFolderStepAt;
    const std::vector<crescent::SidebarFolderBlock> one = {{gfx::Rect(0, 72, 240, 68), true, 34, "a"}};
    CHECK(PinRowFolderStepAt(one, 20, false, true) == PinRowFolderStep::kLeave);
    CHECK(PinRowFolderStepAt(one, 79, false, true) == PinRowFolderStep::kLeave);
    CHECK(PinRowFolderStepAt(one, 80, false, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(one, 300, false, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(one, 131, true, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(one, 132, true, true) == PinRowFolderStep::kReturn);
    CHECK(PinRowFolderStepAt(one, 20, true, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(one, 300, true, false) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt({}, 20, false, true) == PinRowFolderStep::kKeep);
    // Two folders there: above either leaves both; only below both returns.
    const std::vector<crescent::SidebarFolderBlock> two = {{gfx::Rect(0, 72, 240, 34), true, 34, "a"},
                                                           {gfx::Rect(0, 108, 240, 34), true, 34, "b"}};
    CHECK(PinRowFolderStepAt(two, 115, false, true) == PinRowFolderStep::kLeave);
    CHECK(PinRowFolderStepAt(two, 116, false, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(two, 120, true, true) == PinRowFolderStep::kKeep);
    CHECK(PinRowFolderStepAt(two, 134, true, true) == PinRowFolderStep::kReturn);
  }
  // A split view's row under the pointer, taller in a narrow sidebar, keeps
  // the same shares.
  CHECK(!crescent::RowSlotAt({gfx::Rect(0, 0, 60, 68)}, 34, true));
  CHECK(crescent::RowSlotAt({gfx::Rect(0, 0, 60, 68)}, 10, true) == 0u);
  CHECK(crescent::RowSlotAt({gfx::Rect(0, 0, 60, 68)}, 60, true) == 1u);
  std::cout << "ROW_JOIN_PASS\n";
}

// The place a page dropped on a row's middle takes in it (sidebar_row_drop.h): n + 1 equal segments of the whole row, the one under the pointer,
// counted from the right in a right-to-left window, with a margin that keeps the place shown at a boundary; and the index the page is moved to.
void JoinPlaces() {
  using crescent::JoinMoveIndex;
  using crescent::JoinSegmentEdge;
  using crescent::JoinSlotAt;
  const gfx::Rect row(10, 100, 240, 34);  // x 10..249
  const auto slot = [&](int pages, int x, bool rtl = false, std::optional<int> previous = std::nullopt) {
    return JoinSlotAt(row, pages, x, rtl, previous);
  };
  // A single page: two places, left and right half.
  CHECK_EQ(slot(1, 10), 0);
  CHECK_EQ(slot(1, 129), 0);
  CHECK_EQ(slot(1, 130), 1);
  CHECK_EQ(slot(1, 249), 1);
  // A split of two: thirds (80 px).
  CHECK_EQ(slot(2, 10), 0);
  CHECK_EQ(slot(2, 89), 0);
  CHECK_EQ(slot(2, 90), 1);
  CHECK_EQ(slot(2, 169), 1);
  CHECK_EQ(slot(2, 170), 2);
  CHECK_EQ(slot(2, 249), 2);
  // A split of three: quarters (60 px), every segment.
  CHECK_EQ(slot(3, 10), 0);
  CHECK_EQ(slot(3, 69), 0);
  CHECK_EQ(slot(3, 70), 1);
  CHECK_EQ(slot(3, 129), 1);
  CHECK_EQ(slot(3, 130), 2);
  CHECK_EQ(slot(3, 189), 2);
  CHECK_EQ(slot(3, 190), 3);
  CHECK_EQ(slot(3, 249), 3);
  // Outside the row it is the nearest end: the pointer may be left of it or right of it (the area around a row is the row's).
  for (int pages = 1; pages <= 3; ++pages) {
    CHECK_EQ(slot(pages, -500), 0);
    CHECK_EQ(slot(pages, 9), 0);
    CHECK_EQ(slot(pages, 250), pages);
    CHECK_EQ(slot(pages, 5000), pages);
    CHECK_EQ(slot(pages, 5000, /*rtl=*/true), 0);
    CHECK_EQ(slot(pages, -500, /*rtl=*/true), pages);
  }
  // No width, or no pages: the end, as a join always was.
  CHECK_EQ(JoinSlotAt(gfx::Rect(10, 100, 0, 34), 2, 20, false, std::nullopt), 2);
  CHECK_EQ(slot(0, 100), 0);
  // A right-to-left window counts from the right: the mirror of the same row.
  for (int pages = 1; pages <= 3; ++pages)
    for (int x = 10; x < 250; ++x) CHECK_EQ(slot(pages, x, /*rtl=*/true), slot(pages, 10 + 249 - x, /*rtl=*/false));
  CHECK_EQ(slot(2, 249, true), 0);
  CHECK_EQ(slot(2, 170, true), 0);
  CHECK_EQ(slot(2, 169, true), 1);
  CHECK_EQ(slot(2, 10, true), 2);
  // Every pixel has a place, they come in order and every place is reached.
  for (int pages = 1; pages <= 3; ++pages) {
    int last = 0;
    std::set<int> seen;
    for (int x = 10; x < 250; ++x) {
      const int place = slot(pages, x);
      CHECK(place >= last && place <= pages);
      last = place;
      seen.insert(place);
    }
    CHECK_EQ(seen.size(), static_cast<size_t>(pages + 1));
  }
  // The segments the preview is drawn in: equal, covering the row, in step with the places.
  CHECK_EQ(JoinSegmentEdge(240, 3, 0), 0);
  CHECK_EQ(JoinSegmentEdge(240, 3, 1), 80);
  CHECK_EQ(JoinSegmentEdge(240, 3, 3), 240);
  CHECK_EQ(JoinSegmentEdge(100, 3, 1), 34);
  CHECK_EQ(JoinSegmentEdge(100, 3, 2), 67);
  CHECK_EQ(JoinSegmentEdge(100, 3, 3), 100);
  for (int width : {55, 100, 187, 240})
    for (int count = 2; count <= 4; ++count)
      for (int x = 0; x < width; ++x) {
        const int place = JoinSlotAt(gfx::Rect(0, 0, width, 34), count - 1, x, false, std::nullopt);
        CHECK(x >= JoinSegmentEdge(width, count, place) && x < JoinSegmentEdge(width, count, place + 1));
      }
  // Hysteresis: next to the boundary between the shown place and the next, the shown place stays (min(6 px, a sixth of a segment)).
  CHECK_EQ(slot(2, 90, false, 0), 0);   // at the boundary: still 0
  CHECK_EQ(slot(2, 95, false, 0), 0);   // 5 px past it
  CHECK_EQ(slot(2, 96, false, 0), 1);   // 6 px: it moves
  CHECK_EQ(slot(2, 89, false, 1), 1);   // before the boundary: stays 1 within 6 px
  CHECK_EQ(slot(2, 84, false, 1), 1);
  CHECK_EQ(slot(2, 83, false, 1), 0);
  CHECK_EQ(slot(2, 170, false, 1), 1);  // and at the next boundary
  CHECK_EQ(slot(2, 175, false, 1), 1);
  CHECK_EQ(slot(2, 176, false, 1), 2);
  CHECK_EQ(slot(2, 169, false, 2), 2);
  CHECK_EQ(slot(2, 164, false, 2), 2);
  CHECK_EQ(slot(2, 163, false, 2), 1);
  // A jump past the neighbour is not held, and a place that is not one of this row's is ignored.
  CHECK_EQ(slot(2, 240, false, 0), 2);
  CHECK_EQ(slot(2, 15, false, 2), 0);
  CHECK_EQ(slot(2, 96, false, 7), 1);
  CHECK_EQ(slot(2, 96, false, -1), 1);
  // The same on the mirrored row.
  CHECK_EQ(slot(2, 249 - 90 + 10, true, 0), 0);
  CHECK_EQ(slot(2, 249 - 96 + 10, true, 0), 1);
  // The row's ends keep their place when the pointer is outside it.
  CHECK_EQ(slot(2, 5, false, 0), 0);
  CHECK_EQ(slot(2, 255, false, 2), 2);
  CHECK_EQ(slot(2, 255, false, 0), 2);
  // A narrow row (a collapsed sidebar) has little to hold: a sixth of its segments (60 px, three pages: 15 px, 2 px).
  {
    const gfx::Rect narrow(0, 0, 60, 34);
    CHECK_EQ(JoinSlotAt(narrow, 3, 16, false, 0), 0);
    CHECK_EQ(JoinSlotAt(narrow, 3, 17, false, 0), 1);
    CHECK_EQ(JoinSlotAt(narrow, 3, 14, false, 1), 1);
    CHECK_EQ(JoinSlotAt(narrow, 3, 13, false, 1), 1);
    CHECK_EQ(JoinSlotAt(narrow, 3, 12, false, 1), 0);
    // So small a segment holds nothing.
    CHECK_EQ(JoinSlotAt(gfx::Rect(0, 0, 20, 34), 3, 5, false, 0), 1);
    CHECK_EQ(JoinSlotAt(gfx::Rect(0, 0, 20, 34), 3, 4, false, 0), 0);
  }

  // The index the page is moved to, for a row of pages at 4..(3 + n), the page at every index outside it: just before the anchor page, or after the
  // last, found by doing the move on a list.
  for (int n = 1; n <= 3; ++n) {
    const int first = 4;
    const int last = first + n - 1;
    for (int from = 0; from < 10 + n; ++from) {
      if (from >= first && from <= last) continue;
      for (int place = 0; place <= n; ++place) {
        // The strip: the row's pages "r0".. at first.., the page "x" at `from`, other tabs "o<index>".
        std::vector<std::string> strip;
        for (int i = 0; i < 10 + n; ++i)
          strip.push_back(i == from ? "x" : i >= first && i <= last ? "r" + std::to_string(i - first) : "o" + std::to_string(i));
        const int row_first = first;
        const int row_last = last;
        CHECK_EQ(strip[static_cast<size_t>(from)], "x");
        const std::optional<int> anchor = place < n ? std::optional<int>(row_first + place) : std::nullopt;
        const int to = JoinMoveIndex(from, anchor, row_last);
        CHECK(to >= 0 && to < static_cast<int>(strip.size()));
        strip.erase(strip.begin() + from);
        strip.insert(strip.begin() + to, "x");
        const size_t at = static_cast<size_t>(std::ranges::find(strip, "x") - strip.begin());
        CHECK_EQ(static_cast<int>(at), to);
        // Just before r<place>, just after r<place - 1>, and the row's own order is unchanged.
        if (place < n) CHECK_EQ(strip[at + 1], "r" + std::to_string(place));
        if (place > 0) CHECK_EQ(strip[at - 1], "r" + std::to_string(place - 1));
        if (place == 0) CHECK(at == 0 || strip[at - 1].rfind("r", 0) != 0);
        if (place == n) CHECK(at + 1 == strip.size() || strip[at + 1].rfind("r", 0) != 0);
      }
    }
  }
  // A few by number: the row at 3..5, the page at 0 before it or at 8 after it.
  CHECK_EQ(JoinMoveIndex(0, 3, 5), 2);
  CHECK_EQ(JoinMoveIndex(0, 4, 5), 3);
  CHECK_EQ(JoinMoveIndex(0, 5, 5), 4);
  CHECK_EQ(JoinMoveIndex(0, std::nullopt, 5), 5);
  CHECK_EQ(JoinMoveIndex(8, 3, 5), 3);
  CHECK_EQ(JoinMoveIndex(8, 4, 5), 4);
  CHECK_EQ(JoinMoveIndex(8, 5, 5), 5);
  CHECK_EQ(JoinMoveIndex(8, std::nullopt, 5), 6);
  std::cout << "JOIN_PLACES_PASS\n";
}

// Where a split view's pinned row goes when it moves beside another row, over
// every small strip: rows of one to four pages, any two of them, either side.
void SplitRowMoves() {
  using crescent::SplitRowTargetIndex;
  // A pair at 0..1 before and after a single page at 2, and the other way round.
  CHECK_EQ(SplitRowTargetIndex(0, 2, 2, 2, /*before=*/true), 0);
  CHECK_EQ(SplitRowTargetIndex(0, 2, 2, 2, /*before=*/false), 1);
  CHECK_EQ(SplitRowTargetIndex(1, 2, 0, 0, /*before=*/true), 0);
  CHECK_EQ(SplitRowTargetIndex(1, 2, 0, 0, /*before=*/false), 1);
  // Past a longer row: three pages at 0..2 after the four at 3..6.
  CHECK_EQ(SplitRowTargetIndex(0, 3, 3, 6, /*before=*/false), 4);
  CHECK_EQ(SplitRowTargetIndex(4, 3, 0, 3, /*before=*/true), 0);
  int moves = 0;
  for (int rows = 2; rows <= 4; ++rows) {
    int shapes = 1;
    for (int i = 0; i < rows; ++i) shapes *= 4;
    for (int shape = 0; shape < shapes; ++shape) {
      std::vector<int> strip;  // Each page's row.
      std::vector<int> sizes;
      for (int row = 0, rest = shape; row < rows; ++row, rest /= 4) {
        sizes.push_back(1 + rest % 4);
        strip.insert(strip.end(), static_cast<size_t>(sizes.back()), row);
      }
      const auto first_of = [&](int row) {
        return static_cast<int>(std::ranges::find(strip, row) - strip.begin());
      };
      for (int moved = 0; moved < rows; ++moved) {
        const int size = sizes[moved];
        if (size < 2) continue;  // A single page moves by MoveTabBeside.
        for (int next = 0; next < rows; ++next) {
          if (next == moved) continue;
          for (const bool before : {true, false}) {
            const int to = SplitRowTargetIndex(first_of(moved), size, first_of(next),
                                               first_of(next) + sizes[next] - 1, before);
            std::vector<int> others = strip;
            std::erase(others, moved);
            CHECK_GE(to, 0);
            CHECK_LE(to, static_cast<int>(others.size()));
            // Never inside another row (MoveSplitTo's CHECK).
            if (to > 0 && to < static_cast<int>(others.size())) CHECK_NE(others[to - 1], others[to]);
            // A range, not (count, value): the libc++ of Chromium 160.0.8195.45 puts those at the end when there is room and more go in than follow.
            const std::vector<int> pages(static_cast<size_t>(size), moved);
            others.insert(others.begin() + to, pages.begin(), pages.end());
            const auto at = std::ranges::find(others, moved);
            if (before) {
              CHECK(at + size != others.end() && *(at + size) == next);
            } else {
              CHECK(at != others.begin() && *(at - 1) == next);
            }
            ++moves;
          }
        }
      }
    }
  }
  CHECK_EQ(moves, 5232);
  std::cout << "SPLIT_ROW_MOVE_PASS\n";
}

// A dragged row stays where it is (crescent/drag_source_policy.h): its own place among the rows that stay, and when the dimmed copy of it is drawn.
void DragSourcePlaces() {
  using crescent::IsOwnGap;
  using crescent::OwnGap;
  using crescent::SourceMarkShown;
  // Rows that stay at 0, 40, 80 (tops). A row dragged from 40 left the place between the first and the second: gap 1 (one row above it).
  const std::vector<int> kept = {0, 80, 120};  // (the dragged row, at 40, is not among them)
  CHECK(!OwnGap(kept, {}));
  CHECK_EQ(*OwnGap(kept, {40}), 1u);
  CHECK_EQ(*OwnGap(kept, {-10}), 0u);
  CHECK_EQ(*OwnGap(kept, {500}), 3u);
  CHECK_EQ(*OwnGap({}, {40}), 0u);
  // Several dragged rows from one gap are one place; from two gaps, none.
  CHECK_EQ(*OwnGap(kept, {40, 60}), 1u);
  CHECK(!OwnGap(kept, {40, 100}));
  // Only that gap is the row's own: a drop anywhere else is a move.
  CHECK(IsOwnGap(kept, {40}, 1));
  CHECK(!IsOwnGap(kept, {40}, 0));
  CHECK(!IsOwnGap(kept, {40}, 2));
  CHECK(!IsOwnGap(kept, {}, 0));
  // The dimmed place is drawn unless a copy that follows the pointer covers more than half of it (the place 100..134, the copy as tall).
  CHECK(SourceMarkShown(100, 134, 300, 334));   // far away
  CHECK(!SourceMarkShown(100, 134, 100, 134));  // exactly over it
  CHECK(!SourceMarkShown(100, 134, 110, 144));  // 10 px down: 24 of 34 covered
  CHECK(SourceMarkShown(100, 134, 126, 160));   // 8 of 34 covered
  CHECK(SourceMarkShown(100, 134, 117, 151));   // exactly half: shown
  CHECK(!SourceMarkShown(100, 134, 116, 150));  // a pixel more than half
  CHECK(SourceMarkShown(100, 134, 66, 100));    // just above it
  // A Today list scrolled so that rows are out of view: the place counted among the rows in view is offset by the rows above them, so the own place is still
  // the one the row came from. Rows at 0, 36, 72 (two scrolled above the view), the dragged row came from between the second and the third.
  const std::vector<int> all = {-72, -36, 36, 72};  // the rows that stay (the first two above what shows), the dragged one was at 0
  CHECK(crescent::IsOwnViewSlot(all, {0}, 2, 0));    // before the first row in view: the dragged row's own place
  CHECK(!crescent::IsOwnViewSlot(all, {0}, 2, 1));
  CHECK(!crescent::IsOwnViewSlot(all, {0}, 0, 0));   // (counted from the top of the whole list it would be another place)
  CHECK(crescent::IsOwnViewSlot({}, {10}, 0, 0));    // the only row of the list
  std::cout << "DRAG_SOURCE_PASS\n";
}

void RowDrops() {
  using crescent::RowDrop;
  using crescent::RowDropKind;
  using crescent::RowPlace;
  using crescent::SidebarRow;
  using crescent::SourceItem;
  // The pinned outline: a loose pin, an open folder "f" (a pin, then an open
  // subfolder "g" holding a pin), a closed folder "h", then a loose pin.
  // Rows are 34 tall and 2 apart.
  const auto row = [](int y, bool folder, bool expanded, std::string id, std::string list, int depth) {
    return SidebarRow{gfx::Rect(0, y, 240, 34), folder, expanded, std::move(id), std::move(list), depth};
  };
  const std::vector<SidebarRow> rows = {
      row(0, false, false, "p1", "", 0),     row(36, true, true, "f", "", 0),
      row(72, false, false, "p2", "f", 1),   row(108, true, true, "g", "f", 1),
      row(144, false, false, "p3", "g", 2),  row(180, true, false, "h", "", 0),
      row(216, false, false, "p4", "", 0),
  };
  const gfx::Rect area(0, 0, 240, 400);
  const auto at = [&](int y) { return crescent::ResolveRowDrop(rows, gfx::Point(20, y), area); };
  const auto place = [&](int y) { return crescent::RowDropPlace(rows, at(y)); };
  // Pins: the top half before, the bottom half after.
  CHECK(at(5) == (RowDrop{RowDropKind::kBefore, 0}));
  CHECK(at(20) == (RowDrop{RowDropKind::kAfter, 0}));
  CHECK(*place(20) == (RowPlace{"", "f", false}));
  // A folder's header: the middle half into, the top quarter before, the
  // bottom quarter first inside an open folder or after a closed one.
  CHECK(at(50) == (RowDrop{RowDropKind::kInto, 1}));
  CHECK(*place(50) == (RowPlace{"f", "", false}));
  CHECK(at(37) == (RowDrop{RowDropKind::kBefore, 1}));
  CHECK(at(68) == (RowDrop{RowDropKind::kFirstIn, 1}));
  CHECK(*place(68) == (RowPlace{"f", "", true}));
  CHECK(at(212) == (RowDrop{RowDropKind::kAfter, 5}));
  CHECK(*place(212) == (RowPlace{"", "p4", false}));
  // After the last row of a list, the next item of that list (skipping a
  // subfolder's rows), or its end.
  CHECK(*place(100) == (RowPlace{"f", "g", false}));
  CHECK(*place(170) == (RowPlace{"g", "", false}));
  CHECK(*place(240) == (RowPlace{"", "", false}));
  // Gaps go to the nearer row; below the last row, the top level's end.
  CHECK(at(34) == (RowDrop{RowDropKind::kAfter, 0}));
  CHECK(at(35) == (RowDrop{RowDropKind::kBefore, 1}));
  // Just under an open folder's header: first inside it, not after the whole
  // folder. Under a closed one: after it.
  CHECK(at(70) == (RowDrop{RowDropKind::kFirstIn, 1}));
  CHECK(*place(70) == (RowPlace{"f", "", true}));
  CHECK(at(214) == (RowDrop{RowDropKind::kAfter, 5}));
  // An open folder with nothing in it still takes its bottom quarter as
  // first inside; a collapsed one showing kept tabs is closed (the panel
  // reads the folder's collapsed bit, not its visible rows).
  {
    const std::vector<SidebarRow> empty_open = {row(0, true, true, "e", "", 0), row(36, false, false, "q", "", 0)};
    CHECK(crescent::ResolveRowDrop(empty_open, gfx::Point(20, 30), area) == (RowDrop{RowDropKind::kFirstIn, 0}));
    const std::vector<SidebarRow> kept = {row(0, true, false, "c", "", 0), row(36, false, false, "k", "c", 1)};
    CHECK(crescent::ResolveRowDrop(kept, gfx::Point(20, 30), area) == (RowDrop{RowDropKind::kAfter, 0}));
    CHECK(*crescent::RowDropPlace(kept, crescent::ResolveRowDrop(kept, gfx::Point(20, 30), area)) ==
          (RowPlace{"", "", false}));
  }
  CHECK(at(300) == (RowDrop{RowDropKind::kEnd, 0}));
  CHECK(*place(300) == (RowPlace{"", "", false}));
  // Outside the section: nothing. An empty section takes it at its end.
  CHECK(crescent::ResolveRowDrop(rows, gfx::Point(20, 500), area).kind == RowDropKind::kNone);
  CHECK(crescent::ResolveRowDrop({}, gfx::Point(20, 20), area).kind == RowDropKind::kEnd);
  CHECK(!crescent::RowDropPlace(rows, RowDrop{}));

  // Dragging a page: a pin row's middle half joins it, its quarters still
  // place; a full split's middle takes nothing; a row that can't be joined
  // places by halves, and folders are unchanged.
  {
    using crescent::RowJoin;
    std::vector<SidebarRow> pages = rows;
    for (auto& r : pages)
      if (!r.folder) r.join = RowJoin::kYes;
    const auto dragged = [&](const std::vector<SidebarRow>& list, int y) {
      return crescent::ResolveRowDrop(list, gfx::Point(20, y), area);
    };
    CHECK(dragged(pages, 5) == (RowDrop{RowDropKind::kBefore, 0}));
    CHECK(dragged(pages, 8) == (RowDrop{RowDropKind::kJoin, 0}));
    CHECK(dragged(pages, 17) == (RowDrop{RowDropKind::kJoin, 0}));
    CHECK(dragged(pages, 25) == (RowDrop{RowDropKind::kJoin, 0}));
    CHECK(dragged(pages, 26) == (RowDrop{RowDropKind::kAfter, 0}));
    CHECK(dragged(pages, 90) == (RowDrop{RowDropKind::kJoin, 2}));  // A pin in a folder.
    CHECK(!crescent::RowDropPlace(pages, dragged(pages, 90)));       // A join is not a place.
    CHECK(*crescent::RowDropPlace(pages, dragged(pages, 74)) == (RowPlace{"f", "p2", false}));
    CHECK(dragged(pages, 50) == (RowDrop{RowDropKind::kInto, 1}));  // Folders are unchanged.
    std::vector<SidebarRow> full = {row(0, false, false, "s", "", 0)};
    full[0].join = RowJoin::kFull;
    CHECK(dragged(full, 17) == (RowDrop{RowDropKind::kFull, 0}));
    CHECK(!crescent::RowDropPlace(full, dragged(full, 17)));
    CHECK(dragged(full, 3) == (RowDrop{RowDropKind::kBefore, 0}));
    CHECK(dragged(full, 30) == (RowDrop{RowDropKind::kAfter, 0}));
    // Dragging a folder or a split view: no row can be joined, halves place.
    CHECK(at(16) == (RowDrop{RowDropKind::kBefore, 0}));
    CHECK(at(18) == (RowDrop{RowDropKind::kAfter, 0}));
  }

  // Moving in a list's order.
  const std::vector<SourceItem> order = {{"p1", false}, {"f", true}, {"p4", false}};
  const auto ids = [](const std::vector<SourceItem>& items) {
    std::string out;
    for (const auto& item : items) out += (out.empty() ? "" : ",") + item.id;
    return out;
  };
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"x", false}, {"", "f", false})), "p1,x,f,p4");
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"x", false}, {"", "", true})), "x,p1,f,p4");
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"x", false}, {"", "", false})), "p1,f,p4,x");
  // Within the same list: taken out first.
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"p1", false}, {"", "", false})), "f,p4,p1");
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"p4", false}, {"", "f", false})), "p1,p4,f");
  // Before itself (just after the row above it): the slot it already holds.
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"f", true}, {"", "f", false})), "p1,f,p4");
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"p1", false}, {"", "p1", false})), "p1,f,p4");
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"p4", false}, {"", "p4", false})), "p1,f,p4");
  // A missing "before" item puts it at the end.
  CHECK_EQ(ids(crescent::MoveInOrder(order, {"f", true}, {"", "gone", false})), "p1,p4,f");
  // The order's placements put a folder dropped after a pin after it,
  // where its pin anchor alone would have put it before.
  const auto moved = crescent::MoveInOrder(order, {"f", true}, {"", "", false});
  const auto placements = crescent::PlacementsForOrder(moved);
  CHECK(placements.at("f").before_pin == std::string());
  CHECK_EQ(*placements.at("f").slot, 2);

  // "Pin Current Page Below": the new pin goes before what follows the pin, a folder too, whatever place the folder's record says. A folder that holds the
  // same id as no pin is not taken for one.
  const auto below = [&](const char* pin) { return ids(crescent::MoveInOrder(order, {"x", false}, crescent::PlaceBelow(order, "list", pin))); };
  CHECK_EQ(crescent::PlaceBelow(order, "list", "p1").list, "list");
  CHECK_EQ(below("p1"), "p1,x,f,p4");
  CHECK_EQ(below("p4"), "p1,f,p4,x");
  CHECK_EQ(below("gone"), "p1,f,p4,x");
  CHECK_EQ(below("f"), "p1,f,p4,x");

  // A folder can't go inside itself or its descendants.
  const std::map<std::string, std::string> parents = {{"f", ""}, {"g", "f"}, {"h", ""}};
  CHECK(crescent::IsWithinFolder(parents, "f", "f"));
  CHECK(crescent::IsWithinFolder(parents, "g", "f"));
  CHECK(!crescent::IsWithinFolder(parents, "h", "f"));
  CHECK(!crescent::IsWithinFolder(parents, "", "f"));
  CHECK(!crescent::IsWithinFolder(parents, "f", "g"));
  // A cycle in broken records ends the walk.
  const std::map<std::string, std::string> loop = {{"a", "b"}, {"b", "a"}};
  CHECK(!crescent::IsWithinFolder(loop, "a", "z"));
  // Folders in one gap follow the drop's order in the folders array; a
  // nested record keeps its slot.
  {
    base::DictValue data;
    base::ListValue records;
    for (const auto& [id, parent] : std::vector<std::pair<std::string, std::string>>{{"A", ""}, {"C", "A"}, {"B", ""}})
      records.Append(base::DictValue().Set("id", id).Set("parent_id", parent));
    data.Set("folders", std::move(records));
    crescent::OrderFolderRecords(data, {{"B", true}, {"x", false}, {"A", true}});
    std::vector<std::string> array;
    for (const auto& value : *data.FindList("folders")) array.push_back(*value.GetDict().FindString("id"));
    CHECK((array == std::vector<std::string>{"B", "C", "A"}));
    crescent::OrderFolderRecords(data, {{"A", true}, {"B", true}});
    array.clear();
    for (const auto& value : *data.FindList("folders")) array.push_back(*value.GetDict().FindString("id"));
    CHECK((array == std::vector<std::string>{"A", "C", "B"}));
  }
  std::cout << "ROW_DROPS_PASS\n";
}

void StickyHeader() {
  using crescent::StickyHeaderShift;
  using crescent::StickyHeaderShiftFor;
  // In view where it is: nothing moves (at the top, and before the list has scrolled past the header's top).
  CHECK(StickyHeaderShiftFor(0, 120, 400, 800) == StickyHeaderShift{});
  CHECK(StickyHeaderShiftFor(-30, 120, 400, 800) == StickyHeaderShift{});
  CHECK(!StickyHeaderShiftFor(0, 120, 400, 800).stuck());
  // Scrolled 50 past its top: the header goes down 50, inside the pinned box.
  CHECK((StickyHeaderShiftFor(50, 120, 400, 800) == StickyHeaderShift{50, 0}));
  CHECK(StickyHeaderShiftFor(50, 120, 400, 800).stuck());
  // As far as the box's bottom (400 - 120 = 280 under the header), then the box goes down with it.
  CHECK((StickyHeaderShiftFor(280, 120, 400, 800) == StickyHeaderShift{280, 0}));
  CHECK((StickyHeaderShiftFor(1000, 120, 400, 800) == StickyHeaderShift{280, 720}));
  // With no pinned rows the box is the header: only the box moves.
  CHECK((StickyHeaderShiftFor(60, 120, 120, 800) == StickyHeaderShift{0, 60}));
  // The two always add up to how far the list is past the header's top: it stays at the list's top.
  for (int past : {1, 7, 279, 281, 5000}) {
    const StickyHeaderShift shift = StickyHeaderShiftFor(past, 120, 400, 800);
    CHECK(shift.header + shift.box == past);
    CHECK(shift.header >= 0 && shift.header <= 280 && shift.box >= 0);
  }
  // A header taller than half the list, or none, scrolls with it.
  CHECK(StickyHeaderShiftFor(50, 401, 600, 800) == StickyHeaderShift{});
  CHECK((StickyHeaderShiftFor(50, 400, 600, 800) == StickyHeaderShift{50, 0}));
  CHECK(StickyHeaderShiftFor(50, 0, 600, 800) == StickyHeaderShift{});
  std::cout << "STICKY_HEADER_POLICY_PASS\n";
}

void Peek() {
  using crescent::PeekTrigger;
  // Shift-click: a trusted NEW_WINDOW with a gesture, to an http(s) page.
  crescent::PeekClickFacts click{.new_window = true, .user_gesture = true, .trusted_event = true, .http = true};
  CHECK(crescent::DecideShiftClickPeek(click) == PeekTrigger::kShiftClick);
  {
    auto f = click;
    f.trusted_event = false;  // A synthetic click keeps Chromium's popup path.
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
    f = click;
    f.user_gesture = false;
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
    f = click;
    f.new_window = false;  // ⌘-click (a tab) or a plain click.
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
    f = click;
    f.http = false;  // chrome://, file:, javascript: ...
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
    f = click;
    f.source_is_peek = true;  // Never nested: a Peek loads it in itself.
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
    f = click;
    f.setting = false;
    CHECK(crescent::DecideShiftClickPeek(f) == PeekTrigger::kNone);
  }

  // A pin's link to another site.
  crescent::PeekNavigationFacts nav{.primary_main_frame = true, .renderer_initiated = true, .link_click = true,
                                    .transient_activation = true, .http = true, .source_is_pin = true,
                                    .pin_site = "google.com", .current_site = "google.com",
                                    .target_site = "github.com"};
  CHECK(crescent::DecideLeavingPinPeek(nav) == PeekTrigger::kLeavesPin);
  {
    auto f = nav;
    f.target_site = "google.com";  // Within the pin's site (mail. -> docs.google.com).
    CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
    f = nav;
    f.current_site = "github.com";  // Within the page the pin shows now.
    CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
    f = nav;
    f.source_is_pin = false;  // A Today tab navigates as usual.
    CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
    // Not a user's link click: script (location.href from a handler), a
    // form, a POST, history, a reload, an anchor, a subframe, the browser's
    // own navigations (pin restore, typed URLs).
    for (bool crescent::PeekNavigationFacts::*need :
         {&crescent::PeekNavigationFacts::primary_main_frame, &crescent::PeekNavigationFacts::renderer_initiated,
          &crescent::PeekNavigationFacts::link_click, &crescent::PeekNavigationFacts::transient_activation,
          &crescent::PeekNavigationFacts::http, &crescent::PeekNavigationFacts::setting}) {
      f = nav;
      f.*need = false;
      CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
    }
    for (bool crescent::PeekNavigationFacts::*refuse :
         {&crescent::PeekNavigationFacts::form, &crescent::PeekNavigationFacts::post,
          &crescent::PeekNavigationFacts::history, &crescent::PeekNavigationFacts::same_document,
          &crescent::PeekNavigationFacts::reload}) {
      f = nav;
      f.*refuse = true;
      CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
    }
    f = nav;
    f.target_site = "";  // No host to compare.
    CHECK(crescent::DecideLeavingPinPeek(f) == PeekTrigger::kNone);
  }

  // A link or button that opens a new tab (target=_blank, window.open from a click), from any tab, on any site: a Peek.
  {
    const crescent::PeekNewTabFacts page{.foreground_tab = true, .user_gesture = true, .http = true};
    CHECK(crescent::DecideNewTabPeek(page) == PeekTrigger::kNewTab);
    auto f = page;
    f.command_held = true;  // ⌘⇧-click: the person asked for a tab.
    CHECK(crescent::DecideNewTabPeek(f) == PeekTrigger::kNone);
    for (bool crescent::PeekNewTabFacts::*need :
         {&crescent::PeekNewTabFacts::foreground_tab, &crescent::PeekNewTabFacts::user_gesture,
          &crescent::PeekNewTabFacts::http, &crescent::PeekNewTabFacts::setting}) {
      f = page;
      f.*need = false;  // A background tab (⌘-click), no click, not a web page, the setting off.
      CHECK(crescent::DecideNewTabPeek(f) == PeekTrigger::kNone);
    }
  }
  // Split: beside a Today tab, into a split with room, a copy of a pin's page; a full split has none.
  CHECK(crescent::PeekSplitFor(false, 0) == crescent::PeekSplitPlace::kBesideSource);
  CHECK(crescent::PeekSplitFor(false, 2) == crescent::PeekSplitPlace::kIntoSplit);
  CHECK(crescent::PeekSplitFor(false, 3) == crescent::PeekSplitPlace::kIntoSplit);
  CHECK(crescent::PeekSplitFor(false, crescent::kMaxSplitPanes) == crescent::PeekSplitPlace::kNone);
  CHECK(crescent::PeekSplitFor(true, 0) == crescent::PeekSplitPlace::kCopyOfPin);
  CHECK(crescent::PeekSplitFor(true, 2) == crescent::PeekSplitPlace::kCopyOfPin);  // A pinned split: that pane's page.
  // The buttons: a column outside the card's top trailing corner, which gives up width when the margin is too narrow.
  {
    const gfx::Rect area(0, 0, 1000, 800);
    const gfx::Rect wide(50, 32, 900, 736);  // 50 left of it: room for the column.
    CHECK(crescent::PeekCardBesideButtons(wide, area) == wide);
    const gfx::Rect narrow(24, 20, 952, 760);
    const gfx::Rect fitted = crescent::PeekCardBesideButtons(narrow, area);
    CHECK_EQ(area.right() - fitted.right(), crescent::kPeekButtonColumn);
    CHECK_EQ(fitted.x(), narrow.x());
    CHECK_EQ(fitted.height(), narrow.height());
    CHECK(crescent::PeekButtonBounds(fitted, 0) ==
          gfx::Rect(fitted.right() + crescent::kPeekButtonGap, fitted.y(), crescent::kPeekButtonSize, crescent::kPeekButtonSize));
    CHECK_EQ(crescent::PeekButtonBounds(fitted, 2).y(),
             fitted.y() + 2 * (crescent::kPeekButtonSize + crescent::kPeekButtonGap));
    CHECK_LE(crescent::PeekButtonBounds(fitted, 0).right() + crescent::kPeekButtonGap, area.right());
    CHECK(crescent::PeekCardBesideButtons(gfx::Rect(0, 0, 10, 10), gfx::Rect(0, 0, 10, 10)).width() == 0);
  }
  // Sites: the registrable domain, else the host (IPs and localhost differ).
  CHECK_EQ(crescent::PeekSite("mail.Google.com", "google.com"), "google.com");
  CHECK_EQ(crescent::PeekSite("user.github.io", "user.github.io"), "user.github.io");
  CHECK_EQ(crescent::PeekSite("192.168.1.2", ""), "192.168.1.2");
  CHECK_EQ(crescent::PeekSite("LocalHost", ""), "localhost");
  CHECK_NE(crescent::PeekSite("10.0.0.1", ""), crescent::PeekSite("10.0.0.2", ""));
  // Open as Tab: beside the source, after its split, top of Today for a pin.
  CHECK_EQ(crescent::PeekPromoteIndex(false, 5, -1, 3), 6);
  CHECK_EQ(crescent::PeekPromoteIndex(false, 5, 7, 3), 7);  // Source is the split's first pane.
  CHECK_EQ(crescent::PeekPromoteIndex(false, 6, 7, 3), 7);  // Its last pane.
  CHECK_EQ(crescent::PeekPromoteIndex(true, 1, -1, 3), 3);
  std::cout << "PEEK_POLICY_PASS\n";
}

void TabSwitcher() {
  const auto t = [](int ms) { return base::Time::UnixEpoch() + base::Milliseconds(ms); };
  // By recent use, the active tab first; other Spaces' tabs left out.
  CHECK((crescent::RecentTabOrder({{.id = 1, .last_active = t(10)},
                                   {.id = 2, .last_active = t(30)},
                                   {.id = 3, .last_active = t(20), .active = true},
                                   {.id = 4, .last_active = t(40), .visible = false}},
                                  5) == std::vector<int>{3, 2, 1}));
  // A split counts once: its most recent pane, or the active one.
  CHECK((crescent::RecentTabOrder({{.id = 1, .last_active = t(50), .split = 7},
                                   {.id = 2, .last_active = t(40), .split = 7},
                                   {.id = 3, .last_active = t(30)}},
                                  5) == std::vector<int>{1, 3}));
  CHECK((crescent::RecentTabOrder({{.id = 1, .last_active = t(50), .split = 7},
                                   {.id = 2, .last_active = t(10), .split = 7, .active = true},
                                   {.id = 3, .last_active = t(30)}},
                                  5) == std::vector<int>{2, 3}));
  // By when the person had each in front; one never had comes last, whatever
  // Chromium's own time says; a session from before that was kept goes by it.
  CHECK(crescent::SwitcherRecency(int64_t{30}, t(90)) == t(30));
  CHECK(crescent::SwitcherRecency(int64_t{0}, t(90)) == base::Time());
  CHECK(crescent::SwitcherRecency(std::nullopt, t(90)) == t(90));
  CHECK((crescent::RecentTabOrder({{.id = 1, .last_active = crescent::SwitcherRecency(int64_t{0}, t(90))},
                                   {.id = 2, .last_active = crescent::SwitcherRecency(int64_t{20}, t(20))},
                                   {.id = 3, .last_active = t(95), .active = true},
                                   {.id = 4, .last_active = crescent::SwitcherRecency(int64_t{0}, t(99))}},
                                  5) == std::vector<int>{3, 2, 1, 4}));
  // Up to the limit.
  std::vector<crescent::RecentTabFacts> many;
  for (int i = 0; i < 9; ++i) many.push_back({.id = i, .last_active = t(i)});
  CHECK_EQ(crescent::RecentTabOrder(many, crescent::kTabSwitcherLimit).size(), 5u);
  CHECK_EQ(crescent::RecentTabOrder(many, crescent::kTabSwitcherLimit).front(), 8);

  // ⌃Tab starts on the previous tab, ⌃⇧Tab on the oldest; steps wrap.
  crescent::TabSwitcherSession forward(4, true);
  CHECK_EQ(forward.highlight(), 1u);
  CHECK_EQ(*forward.Target(), 1u);
  forward.Step(true);
  forward.Step(true);
  CHECK_EQ(forward.highlight(), 3u);
  forward.Step(true);
  CHECK_EQ(forward.highlight(), 0u);
  CHECK(!forward.Target());  // Back on the active tab: nothing to switch.
  forward.Step(false);
  CHECK_EQ(forward.highlight(), 3u);
  forward.Choose(2);
  CHECK_EQ(forward.highlight(), 2u);
  forward.Choose(9);  // Out of range: unchanged.
  CHECK_EQ(forward.highlight(), 2u);
  crescent::TabSwitcherSession reverse(4, false);
  CHECK_EQ(reverse.highlight(), 3u);
  crescent::TabSwitcherSession single(1, true);
  single.Step(true);
  CHECK(!single.Target());
  std::cout << "TAB_SWITCHER_POLICY_PASS\n";
}

void BulkTabs() {
  using crescent::BulkTabFacts;
  const BulkTabFacts pin{.pinned = true};
  const BulkTabFacts today{};
  // Move to Folder: several pins only; Favorites, split panes, other Spaces
  // and Today tabs stop the whole move.
  CHECK(crescent::CanBulkMoveToFolder({pin, pin}));
  CHECK(!crescent::CanBulkMoveToFolder({pin}));
  CHECK(!crescent::CanBulkMoveToFolder({pin, today}));
  CHECK(!crescent::CanBulkMoveToFolder({pin, {.pinned = true, .split = true}}));
  CHECK(!crescent::CanBulkMoveToFolder({pin, {.pinned = true, .favorite = true}}));
  CHECK(!crescent::CanBulkMoveToFolder({pin, {.pinned = true, .in_space = false}}));
  // Move to Space: pins, Today tabs and splits together; not Favorites or
  // grouped tabs.
  CHECK(crescent::CanBulkMoveToSpace({pin, today, {.split = true}}));
  CHECK(!crescent::CanBulkMoveToSpace({today}));
  CHECK(!crescent::CanBulkMoveToSpace({today, {.pinned = true, .favorite = true}}));
  CHECK(!crescent::CanBulkMoveToSpace({today, {.grouped = true}}));
  CHECK(!crescent::CanBulkMoveToSpace({today, {.in_space = false}}));
  // Keep Loaded is checked only when every tab is kept.
  CHECK(crescent::AllKeptLoaded({{.kept = true}, {.kept = true}}));
  CHECK(!crescent::AllKeptLoaded({{.kept = true}, {}}));
  CHECK(!crescent::AllKeptLoaded({}));
  CHECK_EQ(crescent::UnloadableCount({{.unloadable = true}, {}, {.unloadable = true}}), 2u);
  // Links: one per line, in order, without empty ones.
  CHECK_EQ(crescent::JoinTabLinks({GURL("https://a.test/"), GURL(), GURL("https://b.test/x")}), "https://a.test/\nhttps://b.test/x");
  CHECK_EQ(crescent::JoinTabLinks({}), "");
  // Copy N Links never copies a sign-in: a page opened as https://user:secret@host/ is copied as the page, the rest of its address as it was;
  // an address that is not valid has no link (it is skipped, not copied as written).
  CHECK_EQ(crescent::JoinTabLinks({GURL("https://user:secret@a.test:8443/x?q=1#f"), GURL("https://b.test/"), GURL("http://:only@c.test/")}),
           "https://a.test:8443/x?q=1#f\nhttps://b.test/\nhttp://c.test/");
  CHECK_EQ(crescent::JoinTabLinks({GURL("https://user:secret@[bad"), GURL(), GURL("https://ok.test/")}), "https://ok.test/");
  CHECK_EQ(crescent::JoinTabLinks({GURL("view-source:https://user:secret@a.test/p#top"), GURL("https://user@b.test/")}),
           "view-source:https://a.test/p#top\nhttps://b.test/");
  // The wrappers that hold a page's address inside their own (blob:, filesystem:, view-source: of either) are copied as the page too.
  CHECK_EQ(crescent::JoinTabLinks({GURL("blob:https://user:secret@a.test/0b5d3a4e-0000-4000-8000-000000000001"), GURL("filesystem:https://user:secret@a.test/temporary/a"),
                                   GURL("view-source:filesystem:https://user:secret@a.test/temporary/a#top"), GURL("view-source:blob:https://user:secret@a.test/id")}),
           "blob:https://a.test/0b5d3a4e-0000-4000-8000-000000000001\nfilesystem:https://a.test/temporary/a\nview-source:filesystem:https://a.test/temporary/a#top\nview-source:blob:https://a.test/id");
  // Wrappers with no sign-in are copied as they are (an opaque-origin blob: is a link, not nothing).
  CHECK_EQ(crescent::JoinTabLinks({GURL("blob:null/0b5d3a4e-0000-4000-8000-000000000001"), GURL("view-source:https://a.test/p?q=a@b#t")}),
           "blob:null/0b5d3a4e-0000-4000-8000-000000000001\nview-source:https://a.test/p?q=a@b#t");
  CHECK(crescent::JoinTabLinks({GURL("https://user:secret@a.test/"), GURL("https://x:y@b.test/")}).find("secret") == std::string::npos);
  CHECK_EQ(crescent::JoinTabLinks({GURL("https://user:secret@[bad")}), "");
  std::cout << "TAB_LINKS_PASS\n";
  CHECK(crescent::BulkLabel(u"Copy ", 3, u" Links") == u"Copy 3 Links");
  CHECK(crescent::BulkCopyLabel(0) == u"Copy Links");
  CHECK(crescent::BulkCopyLabel(1) == u"Copy 1 Link");
  CHECK(crescent::BulkCopyLabel(3) == u"Copy 3 Links");
  CHECK(crescent::BulkUnloadLabel(0) == u"Unload Tabs");
  CHECK(crescent::BulkUnloadLabel(1) == u"Unload 1 Tab");
  CHECK(crescent::BulkUnloadLabel(4) == u"Unload 4 Tabs");
  std::cout << "BULK_TABS_PASS\n";
}

// Little Crescent windows come in front of larger windows while Mission Control is open, and go back after it.
void MissionControlPile() {
  using crescent::PileLift;
  using crescent::PileLifts;
  using crescent::PileReturn;
  using Windows = std::vector<crescent::PileWindow>;
  using Lifts = std::vector<PileLift>;
  using Numbers = std::vector<int64_t>;
  constexpr int64_t kMain = 1, kOther = 2, kA = 11, kB = 12, kC = 13, kApp = 90;
  const auto main = [](int64_t number, int64_t screen = 1, int64_t area = 100) {
    return crescent::PileWindow{.number = number, .screen = screen, .area = area};
  };
  const auto little = [](int64_t number, int64_t screen = 1, int64_t area = 40) {
    return crescent::PileWindow{.number = number, .screen = screen, .area = area, .little = true};
  };
  CHECK(PileLifts({}).empty());
  CHECK(PileLifts(Windows{main(kMain)}).empty());
  CHECK(PileLifts(Windows{little(kA), little(kB)}).empty());
  // In front already: nothing moves.
  CHECK(PileLifts(Windows{little(kA), main(kMain)}).empty());
  // Behind the main window: each goes directly in front of it, the front one first, so they keep their order.
  CHECK(PileLifts(Windows{main(kMain), little(kA), little(kB)}) == (Lifts{{kA, kMain}, {kB, kMain}}));
  CHECK(PileLifts(Windows{little(kA), main(kMain), little(kB)}) == (Lifts{{kB, kMain}}));
  // Behind two larger windows: in front of both.
  CHECK(PileLifts(Windows{main(kOther), main(kMain), little(kA)}) == (Lifts{{kA, kOther}}));
  // A window no larger than it doesn't hide it, and would be hidden by it.
  CHECK(PileLifts(Windows{main(kOther, 1, 40), little(kA)}).empty());
  CHECK(PileLifts(Windows{main(kOther, 1, 30), main(kMain), little(kA)}) == (Lifts{{kA, kMain}}));
  // Another display has its own pile.
  CHECK(PileLifts(Windows{main(kMain, 2), little(kA)}).empty());
  CHECK(PileLifts(Windows{main(kMain, 2), main(kOther), little(kA)}) == (Lifts{{kA, kOther}}));

  // Drawn as in Mission Control: both windows smaller than they are.
  using crescent::DrawnInPile;
  using Rect = crescent::PileRect;
  const Rect large{0, 30, 1720, 1410}, little_one{1238, 488, 1000, 752};
  CHECK(DrawnInPile({large, {1177, 88, 1104, 905}}, {little_one, {1389, 549, 643, 483}}));
  CHECK(DrawnInPile({large, {215, 206, 1290, 1058}}, {little_one, {1144, 542, 750, 564}}));     // both smaller, about one point
  CHECK(!DrawnInPile({large, large}, {little_one, little_one}));
  CHECK(!DrawnInPile({large, {1, 31, 1719, 1410}}, {little_one, {1237, 488, 1001, 752}}));    // rounding
  CHECK(!DrawnInPile({large, {300, 30, 1720, 1410}}, {little_one, little_one}));                   // one is dragged
  CHECK(!DrawnInPile({large, large}, {little_one, {1300, 520, 500, 376}}));                     // one opens or closes
  CHECK(!DrawnInPile({large, {-900, 30, 1720, 1410}}, {little_one, {338, 488, 1000, 752}}));  // their Space slides away
  CHECK(!DrawnInPile({large, {-1706, 41, 1720, 1410}}, {little_one, {251, 517, 1000, 752}}));  // Show Desktop

  // Mission Control closes: each window goes straight back (as measured on macOS 27.2.1).
  using crescent::HeadingHome;
  const Rect main_place{0, 30, 1720, 1410}, main_rest{1029, 189, 977, 801};
  const Rect little_place{1262, 387, 1001, 752}, little_rest{1267, 87, 568, 427};
  CHECK(HeadingHome(main_rest, {935, 175, 1045, 857}, main_place));
  CHECK(HeadingHome(little_rest, {1266, 114, 608, 457}, little_place));  // it hardly moves sideways
  CHECK(HeadingHome(main_rest, main_place, main_place));
  CHECK(!HeadingHome(main_rest, main_rest, main_place));
  CHECK(!HeadingHome(main_rest, {1020, 188, 983, 806}, main_place));   // too little to tell
  CHECK(!HeadingHome(main_rest, {935, 260, 1045, 857}, main_place));   // the pile rearranges
  CHECK(!HeadingHome(main_rest, {1100, 200, 926, 759}, main_place));   // and gets smaller
  CHECK(!HeadingHome({10, 30, 1720, 1410}, {5, 30, 1720, 1410}, main_place));
  CHECK(!HeadingHome({400, 30, 1720, 1410}, {200, 30, 1720, 1410}, main_place));  // one side alone doesn't tell

  // Dismissed: directly behind what was in front of it. Another app's window counts.
  CHECK_EQ(PileReturn(kA, Numbers{kMain}, Numbers{kA, kB, kMain, kApp}), kMain);
  CHECK_EQ(PileReturn(kB, Numbers{kMain, kA}, Numbers{kB, kMain, kA, kApp}), kA);
  CHECK_EQ(PileReturn(kA, Numbers{kMain, kApp}, Numbers{kA, kMain, kApp}), kApp);
  // Another Little Crescent window was picked and is in front: the rest still go behind the main window.
  CHECK_EQ(PileReturn(kB, Numbers{kMain, kA}, Numbers{kA, kB, kMain}), kMain);
  // One of the windows that were in front of it was picked: still behind them all.
  CHECK_EQ(PileReturn(kA, Numbers{kMain, kApp}, Numbers{kApp, kA, kMain}), kMain);
  // All of them, from one look at the screen: back in the order they had.
  using crescent::PileReturns;
  using Moves = std::vector<crescent::PileMove>;
  const std::map<int64_t, Numbers> lifted{{kA, {kMain}}, {kB, {kMain, kA}}, {kC, {kMain, kA, kB, kApp}}};
  CHECK(PileReturns(lifted, Numbers{kA, kB, kC, kMain, kApp}, kMain) == (Moves{{kA, kMain}, {kB, kA}, {kC, kApp}}));
  CHECK(PileReturns(lifted, Numbers{kB, kA, kC, kMain, kApp}, kB) == (Moves{{kA, kMain}, {kC, kApp}}));
  CHECK(PileReturns(lifted, Numbers{kMain, kApp}, 0).empty());
  CHECK(PileReturns({}, Numbers{kA, kMain}, 0).empty());
  CHECK(PileReturns(lifted, Numbers{kC, kA, kMain}, 0) == (Moves{{kC, kMain}, {kA, kMain}}));  // kB is on another Space; back to kMain, kA, kC
  // Behind them already, or none of them is on screen.
  CHECK_EQ(PileReturn(kA, Numbers{kMain}, Numbers{kMain, kC, kA}), 0);
  CHECK_EQ(PileReturn(kA, Numbers{kMain}, Numbers{kA, kC}), 0);
  CHECK_EQ(PileReturn(kA, Numbers{kMain}, Numbers{kMain, kC}), 0);
}

void QuickWindow() {
  using crescent::ExternalLinkFacts;
  // Plain web links from other apps open in a Quick Window; anything else,
  // or with the setting off, keeps Chromium's own handling.
  CHECK(crescent::OpensInQuickWindow({}));
  CHECK(!crescent::OpensInQuickWindow({.setting_on = false}));
  CHECK(!crescent::OpensInQuickWindow({.off_the_record = true}));
  CHECK(!crescent::OpensInQuickWindow({.untrusted_launch = true}));
  CHECK(!crescent::OpensInQuickWindow({.web = false}));
  CHECK(!crescent::OpensInQuickWindow({.window_open = false}));
  // The right-click menu's "Open Link in Little Crescent": web links anywhere, a file link only from a file page.
  CHECK(crescent::LinkOpensInLittleCrescent(true, "https", "https"));
  CHECK(crescent::LinkOpensInLittleCrescent(true, "http", "file"));
  CHECK(crescent::LinkOpensInLittleCrescent(true, "file", "file"));
  CHECK(!crescent::LinkOpensInLittleCrescent(true, "file", "https"));
  CHECK(!crescent::LinkOpensInLittleCrescent(true, "javascript", "https"));
  CHECK(!crescent::LinkOpensInLittleCrescent(true, "chrome", "file"));
  CHECK(!crescent::LinkOpensInLittleCrescent(false, "https", "https"));
  // A routing rule wins over the Quick Window, even with that setting off,
  // but never for a private Profile, a wrapped link or a file.
  using crescent::ExternalLinkDestination;
  CHECK(crescent::ExternalLinkDestinationFor({}, true) == ExternalLinkDestination::kRoutedSpace);
  CHECK(crescent::ExternalLinkDestinationFor({.setting_on = false}, true) == ExternalLinkDestination::kRoutedSpace);
  CHECK(crescent::ExternalLinkDestinationFor({.setting_on = false}, false) == ExternalLinkDestination::kAsBefore);
  CHECK(crescent::ExternalLinkDestinationFor({.off_the_record = true}, true) == ExternalLinkDestination::kAsBefore);
  CHECK(crescent::ExternalLinkDestinationFor({.untrusted_launch = true}, true) == ExternalLinkDestination::kAsBefore);
  CHECK(crescent::ExternalLinkDestinationFor({.web = false}, true) == ExternalLinkDestination::kAsBefore);
  CHECK(crescent::ExternalLinkDestinationFor({.window_open = false}, true) == ExternalLinkDestination::kAsBefore);
  // Centred at 1000×720 in a large work area, stepping down-right per open
  // window and wrapping after six.
  const gfx::Rect screen(0, 25, 1920, 1055);
  CHECK_EQ(crescent::QuickWindowBounds(screen, 0), gfx::Rect(460, 192, 1000, 720));
  CHECK_EQ(crescent::QuickWindowBounds(screen, 1), gfx::Rect(484, 216, 1000, 720));
  CHECK_EQ(crescent::QuickWindowBounds(screen, 6), crescent::QuickWindowBounds(screen, 0));
  // A small screen keeps a margin; the window never leaves the work area.
  const gfx::Rect small(100, 0, 800, 600);
  CHECK_EQ(crescent::QuickWindowBounds(small, 0), gfx::Rect(140, 40, 720, 520));
  CHECK(small.Contains(crescent::QuickWindowBounds(small, 5)));
  CHECK(crescent::QuickWindowOpenLabel(u"Work") == u"Open in Work");
  CHECK(crescent::QuickWindowOpenLabel(u"") == u"Open in Window");
  const gfx::Rect address_field(125, 5, 640, 22);
  CHECK_EQ(crescent::QuickWindowAddressPreviewBounds(address_field, 500, 100), gfx::Rect(450, 5, 100, 22));
  CHECK_EQ(crescent::QuickWindowAddressPreviewBounds(address_field, 145, 100), gfx::Rect(125, 5, 100, 22));
  CHECK_EQ(crescent::QuickWindowAddressPreviewBounds(address_field, 750, 100), gfx::Rect(665, 5, 100, 22));
  const gfx::Rect narrow_field(125, 5, 52, 22);
  CHECK_EQ(crescent::QuickWindowAddressPreviewBounds(narrow_field, 180, 100), narrow_field);
  std::cout << "QUICK_WINDOW_POLICY_PASS\n";
}

void LinkRouting() {
  using crescent::LinkRoute;
  using crescent::LinkRouteMatch;
  // Patterns: trimmed and lowercased; a site loses scheme, www., port, path.
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kContains, u"  JIRA "), "jira");
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"https://www.GitHub.com:443/org?x"),
           "github.com");
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"docs.google.com."), "docs.google.com");
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kContains, u"   "));
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"git hub.com"));
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"user@site.com"));
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"a..b"));
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kContains, std::u16string(201, u'a')));
  // Sites go through GURL: punycode, logins refused, IPs canonical, and
  // "www." kept when only a public suffix would remain.
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"https://Bücher.example/path"),
           "xn--bcher-kva.example");
  CHECK(!crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"https://user:pass@github.com/foo"));
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"https://[2001:DB8::1]/"), "[2001:db8::1]");
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"www.www.github.com"), "github.com");
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"https://www.com/"), "www.com");
  CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, u"www.co.uk"), "www.co.uk");
  // Normalizing again changes nothing, so every saved rule reads back.
  for (const char16_t* input : {u"https://www.GitHub.com:443/org?x", u"https://Bücher.example/path",
                                u"www.www.github.com", u"https://www.com/", u"https://[2001:DB8::1]/",
                                u"192.168.1.1", u"docs.google.com."}) {
    const auto once = crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, input);
    CHECK(once);
    CHECK_EQ(*crescent::NormalizeRoutePattern(LinkRouteMatch::kSite, base::UTF8ToUTF16(*once)), *once);
  }
  // A site matches itself and its subdomains, never a lookalike.
  const LinkRoute github{LinkRouteMatch::kSite, "github.com", "work"};
  CHECK(crescent::LinkRouteMatches(github, GURL("https://github.com/x")));
  CHECK(crescent::LinkRouteMatches(github, GURL("https://gist.GITHUB.com/")));
  CHECK(!crescent::LinkRouteMatches(github, GURL("https://notgithub.com/")));
  CHECK(!crescent::LinkRouteMatches(github, GURL("https://github.com.evil.test/")));
  CHECK(!crescent::LinkRouteMatches(github, GURL("file:///github.com")));
  // A trailing dot is still the same site.
  CHECK(crescent::LinkRouteMatches(github, GURL("https://github.com./org")));
  CHECK(crescent::LinkRouteMatches(github, GURL("https://www.github.com./org")));
  // An international site matches in its punycode form.
  const LinkRoute books{LinkRouteMatch::kSite, "xn--bcher-kva.example", "work"};
  CHECK(crescent::LinkRouteMatches(books, GURL("http://Bücher.example/")));
  // Addresses match only themselves, never as a suffix.
  CHECK(!crescent::LinkRouteMatches({LinkRouteMatch::kSite, "8.8", "work"}, GURL("https://8.8.8.8/")));
  CHECK(!crescent::LinkRouteMatches({LinkRouteMatch::kSite, "168.1.1", "work"}, GURL("https://192.168.1.1/")));
  CHECK(crescent::LinkRouteMatches({LinkRouteMatch::kSite, "192.168.1.1", "work"}, GURL("https://192.168.1.1/x")));
  CHECK(crescent::LinkRouteMatches({LinkRouteMatch::kSite, "[2001:db8::1]", "work"}, GURL("https://[2001:db8::1]/")));
  CHECK(!crescent::LinkRouteMatches({LinkRouteMatch::kSite, "[2001:db8::1]", "work"}, GURL("https://[2001:db8::2]/")));
  // A bare public suffix kept as "www.com" doesn't match every .com site.
  CHECK(!crescent::LinkRouteMatches({LinkRouteMatch::kSite, "www.com", "work"}, GURL("https://example.com/")));
  // Contains looks at the whole link, case-insensitively.
  const LinkRoute jira{LinkRouteMatch::kContains, "jira", "work"};
  CHECK(crescent::LinkRouteMatches(jira, GURL("https://example.atlassian.net/JIRA/browse/X-1")));
  CHECK(!crescent::LinkRouteMatches(jira, GURL("https://example.com/")));
  // It reads the site, path and query, never a login, the fragment or the
  // scheme.
  CHECK(!crescent::LinkRouteMatches(jira, GURL("https://jira@evil.example/")));
  CHECK(!crescent::LinkRouteMatches(jira, GURL("https://evil.example/#jira")));
  CHECK(crescent::LinkRouteMatches(jira, GURL("https://evil.example/?x=JIRA")));
  CHECK(!crescent::LinkRouteMatches({LinkRouteMatch::kContains, "http", "work"}, GURL("https://example.com/")));
  CHECK(crescent::LinkRouteMatches({LinkRouteMatch::kContains, "café", "work"}, GURL("https://example.com/caf%C3%A9")));
  // The first matching rule whose Space still exists wins.
  const LinkRoute gone{LinkRouteMatch::kSite, "github.com", "deleted"};
  const LinkRoute home{LinkRouteMatch::kContains, "github", "home"};
  const std::set<std::string> spaces{"work", "home"};
  CHECK_EQ(*crescent::RouteLink({gone, github, home}, GURL("https://github.com/"), spaces), "work");
  CHECK_EQ(*crescent::RouteLink({home, github}, GURL("https://github.com/"), spaces), "home");
  CHECK(!crescent::RouteLink({github}, GURL("https://example.com/"), spaces));
  // Stored rules round-trip; malformed or unnormalized entries are dropped.
  auto stored = crescent::WriteLinkRoutes({github, jira});
  base::DictValue bad;
  bad.Set("match", "site");
  bad.Set("pattern", "WWW.Example.com");
  bad.Set("space", "work");
  stored.Append(std::move(bad));
  stored.Append("not a rule");
  const auto read = crescent::ReadLinkRoutes(stored);
  CHECK_EQ(read.size(), 2u);
  CHECK(read[0].match == LinkRouteMatch::kSite && read[0].pattern == "github.com" && read[0].space == "work");
  CHECK(read[1].match == LinkRouteMatch::kContains && read[1].pattern == "jira");
  CHECK(crescent::LinkRouteDescription(github, u"Work") == u"Links to github.com open in Work");
  CHECK(crescent::LinkRouteDescription(jira, u"") == u"Links containing “jira” open in a removed Space");
  std::cout << "LINK_ROUTING_PASS\n";
}

void SplitLayout() {
  auto near = [](const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (std::abs(a[i] - b[i]) > 1e-9) return false;
    return true;
  };
  CHECK(near(crescent::EvenFractions(3), {1.0 / 3, 1.0 / 3, 1.0 / 3}));
  CHECK(crescent::EvenFractions(0).empty());
  // Saved shares are normalized; a wrong count or a bad share starts even.
  CHECK(near(crescent::SeedFractions({2, 1, 1}, 3), {0.5, 0.25, 0.25}));
  CHECK(near(crescent::SeedFractions({0.5, 0.5}, 3), crescent::EvenFractions(3)));
  CHECK(near(crescent::SeedFractions({0.5, 0, 0.5}, 3), crescent::EvenFractions(3)));
  // A divider moves only its two neighbours and stops at the minimum.
  CHECK(near(crescent::ResizeDivider({0.25, 0.25, 0.5}, 0, 0.1), {0.35, 0.15, 0.5}));
  CHECK(near(crescent::ResizeDivider({0.25, 0.25, 0.5}, 0, 0.5), {0.4, 0.1, 0.5}));
  CHECK(near(crescent::ResizeDivider({0.25, 0.25, 0.5}, 1, -0.5), {0.25, 0.1, 0.65}));
  CHECK(near(crescent::ResizeDivider({0.5, 0.5}, 1, 0.1), {0.5, 0.5}));  // No such divider.
  // A new page takes 1/(n+1); the rest keep their proportions.
  CHECK(near(crescent::InsertPane({0.75, 0.25}, 2), {0.5, 1.0 / 6, 1.0 / 3}));
  CHECK(near(crescent::InsertPane({0.5, 0.5}, 0), {1.0 / 3, 1.0 / 3, 1.0 / 3}));
  CHECK(near(crescent::RemovePane({0.5, 0.25, 0.25}, 0), {0.5, 0.5}));
  // Pixel lengths always fill the row exactly.
  const auto even = crescent::PaneLengths(crescent::EvenFractions(3), 1000, 10, 100);
  CHECK_EQ(even.size(), 3u);
  CHECK_EQ(even[0] + even[1] + even[2] + 2 * 10, 1000);
  CHECK(std::abs(even[0] - even[2]) <= 2);
  const auto skewed = crescent::PaneLengths({0.9, 0.05, 0.05}, 1000, 0, 200);
  CHECK_EQ(skewed[0] + skewed[1] + skewed[2], 1000);
  CHECK_GE(skewed[1], 200);
  CHECK_GE(skewed[2], 200);
  // A row too narrow for every minimum shares what there is.
  const auto tight = crescent::PaneLengths(crescent::EvenFractions(4), 300, 4, 200);
  CHECK_EQ(tight[0] + tight[1] + tight[2] + tight[3] + 3 * 4, 300);
  // The first page's own floor (a page bar under the window buttons) comes from the widest others.
  const auto first = crescent::PaneLengths({0.05, 0.45, 0.5}, 1000, 0, 120, 140);
  CHECK_EQ(first[0] + first[1] + first[2], 1000);
  CHECK_EQ(first[0], 140);
  CHECK_GE(first[1], 120);
  // Four pages in too narrow a window share it evenly, floor or not.
  const auto narrow = crescent::PaneLengths(crescent::EvenFractions(4), 460, 4, 120, 140);
  CHECK_EQ(narrow[0] + narrow[1] + narrow[2] + narrow[3] + 3 * 4, 460);
  CHECK_GE(narrow[0], 112);
  CHECK_GE(narrow[3], 100);
  // What the first page needs it takes beyond an even share, while the others keep their least, so the
  // leading page bar still has room for a security warning beside the window buttons.
  const auto needed = crescent::PaneLengths(crescent::EvenFractions(4), 460, 4, 120, 207, 70, 207);
  CHECK_EQ(needed[0] + needed[1] + needed[2] + needed[3] + 3 * 4, 460);
  CHECK_EQ(needed[0], 207);
  for (int page = 1; page < 4; ++page) CHECK_GE(needed[page], 70);
  const auto crowded = crescent::PaneLengths(crescent::EvenFractions(4), 340, 4, 120, 207, 70, 207);
  CHECK_EQ(crowded[0] + crowded[1] + crowded[2] + crowded[3] + 3 * 4, 340);
  CHECK_EQ(crowded[0], 118);
  for (int page = 1; page < 4; ++page) CHECK_EQ(crowded[page], 70);
  // A first page that needs no more than the others shares a tight row evenly, comfort floor or not.
  CHECK(crescent::PaneLengths(crescent::EvenFractions(4), 340, 4, 120, 140, 80, 80) ==
        crescent::PaneLengths(crescent::EvenFractions(4), 340, 4, 120));
  // A row with room for every floor is unchanged by them.
  CHECK(crescent::PaneLengths({0.05, 0.45, 0.5}, 1000, 0, 120, 140, 70, 70) == first);
  // A row with room for every floor squeezes no page below it for the first page's need.
  // The last page gets what it needs from those between, never from the first (on Windows the row is given from the window buttons' end).
  CHECK((crescent::PaneLengths(crescent::EvenFractions(4), 514, 0, 140, 214, 80, 214, 140) == std::vector<int>{214, 80, 80, 140}));
  CHECK(crescent::PaneLengths({0.7, 0.3}, 300, 0, 120, 175, 80, 175, 140) == crescent::PaneLengths({0.7, 0.3}, 300, 0, 120, 175, 80, 175));
  const auto roomy = crescent::PaneLengths(crescent::EvenFractions(4), 608, 16, 120, 175, 80, 175);
  CHECK_EQ(roomy[0] + roomy[1] + roomy[2] + roomy[3] + 3 * 16, 608);
  CHECK_EQ(roomy[0], 175);
  for (int page = 1; page < 4; ++page) CHECK_GE(roomy[page], 120);
  std::cout << "SPLIT_LAYOUT_PASS\n";
}

void NowPlaying() {
  using crescent::NowPlayingCandidate;
  using crescent::NowPlayingOwner;
  using crescent::RankNowPlaying;
  using Pages = std::vector<NowPlayingCandidate>;
  // Nothing playing, or only the tab on screen: no card.
  CHECK(!NowPlayingOwner({}));
  CHECK(!NowPlayingOwner({{.id = 1, .playing = true, .controllable = true, .on_screen = true, .started = 5}}));
  // Of several pages that play, one has the card: the one started last.
  CHECK(NowPlayingOwner({{.id = 1, .playing = true, .controllable = true, .started = 1},
                         {.id = 2, .playing = true, .controllable = true, .started = 2}}) == 2);
  // With no card yet, playing beats held paused, even an older start.
  CHECK(NowPlayingOwner({{.id = 1, .controllable = true, .held = true, .started = 9},
                         {.id = 2, .playing = true, .controllable = true, .started = 3}}) == 2);
  // A short sound that can't be paused (a chat ping) doesn't take the card;
  // one that lasts does, but media that can be paused still wins.
  CHECK(!NowPlayingOwner({{.id = 4, .playing = true, .started = 8}}));
  CHECK(NowPlayingOwner({{.id = 4, .playing = true, .sustained = true, .started = 8}}) == 4);
  CHECK(NowPlayingOwner({{.id = 1, .playing = true, .controllable = true, .started = 1},
                         {.id = 4, .playing = true, .sustained = true, .started = 8}}) == 1);
  // A held paused card shows only when it can be resumed and isn't dismissed.
  CHECK(NowPlayingOwner({{.id = 3, .controllable = true, .held = true}}) == 3);
  CHECK(!NowPlayingOwner({{.id = 3, .controllable = false, .held = true}}));
  CHECK(!NowPlayingOwner({{.id = 3, .controllable = true, .held = false}}));
  CHECK(!NowPlayingOwner({{.id = 3, .playing = true, .controllable = true, .dismissed = true}}));
  // Same start: the lower id, so the choice is stable.
  CHECK(NowPlayingOwner({{.id = 7, .playing = true, .controllable = true, .started = 4},
                         {.id = 6, .playing = true, .controllable = true, .started = 4}}) == 6);
  CHECK(RankNowPlaying({{.id = 1, .playing = true, .controllable = true, .started = 2},
                        {.id = 2, .playing = true, .controllable = true, .started = 5},
                        {.id = 3, .controllable = true, .held = true, .started = 9},
                        {.id = 4, .playing = true, .sustained = true, .started = 7},
                        {.id = 5, .playing = true, .controllable = true, .on_screen = true, .started = 8},
                        {.id = 6, .playing = true, .controllable = true, .dismissed = true, .started = 6},
                        {.id = 7, .playing = true, .started = 3}}) == (std::vector<int>{2, 1, 4, 3}));

  // Step by step, as a window sees it: 1 plays, then 2 is started, and the keys with it.
  Pages two = {{.id = 1, .playing = true, .controllable = true, .started = 1},
               {.id = 2, .playing = true, .controllable = true, .keys = true, .started = 2}};
  CHECK(NowPlayingOwner(two, 1) == 2);
  CHECK(NowPlayingOwner(two) == 2);
  // 2 is paused from the card: the keys still act on it, and it keeps the card though 1 plays.
  two[1].playing = false;
  two[1].held = true;
  CHECK(NowPlayingOwner(two, 2) == 2);
  // Between two tracks it has no media at all for a moment, and the keys go to 1, which was started before: the card waits. When no track follows,
  // 1 has it. The same while the next track plays and cannot be paused yet.
  two[1].controllable = two[1].keys = false;
  two[0].keys = true;
  two[1].gap = true;
  CHECK(NowPlayingOwner(two, 2) == 2);
  two[1].playing = true;
  CHECK(NowPlayingOwner(two, 2) == 2);
  // ... but not for one that is started meanwhile.
  two[0].started = 3;
  CHECK(NowPlayingOwner(two, 2) == 1);
  two[0].started = 1;
  two[1].playing = false;
  two[1].gap = false;
  CHECK(NowPlayingOwner(two, 2) == 1);
  // A gap keeps a card, it does not bring one; nor for a page that is looked at or closed.
  two[1].gap = true;
  CHECK(NowPlayingOwner(two, 1) == 1);
  CHECK(NowPlayingOwner(two) == 1);
  two[1].on_screen = true;
  CHECK(NowPlayingOwner(two, 2) == 1);
  // The page the keys act on is closed from the card, or on screen: the other one has it.
  two = {{.id = 1, .playing = true, .controllable = true, .started = 1},
         {.id = 2, .playing = true, .controllable = true, .dismissed = true, .keys = true, .started = 2}};
  CHECK(NowPlayingOwner(two, 2) == 1);
  two[1].dismissed = false;
  two[1].on_screen = true;
  CHECK(NowPlayingOwner(two, 2) == 1);
  // ... and is left while it plays: the card goes to it.
  two[1].on_screen = false;
  CHECK(NowPlayingOwner(two, 1) == 2);
  // It was paused in front of the person: no card for it, and 1, which plays, keeps the one it has.
  two[1].playing = false;
  CHECK(NowPlayingOwner(two, 1) == 1);
  // The page of the card is closed (it is not there any more).
  CHECK(NowPlayingOwner({two[0]}, 2) == 1);
  CHECK(!NowPlayingOwner({}, 2));
  // The next track of 1's playlist takes the keys, and the card with them.
  two[1] = {.id = 2, .playing = true, .controllable = true, .started = 2};
  two[0].keys = true;
  two[0].started = 3;
  CHECK(NowPlayingOwner(two, 2) == 1);
  // 2 is muted from the card and the keys go to 1: the card stays, so that a second press unmutes it, until 1 is started again.
  two[1].muted = true;
  two[0].started = 1;
  CHECK(NowPlayingOwner(two, 2) == 2);
  CHECK(NowPlayingOwner(two, 1) == 1);
  two[0].started = 4;
  CHECK(NowPlayingOwner(two, 2) == 1);
  // The keys act on something that has no card here (another Profile, a page on screen): the card stays where it is, however new another start.
  two[1].muted = false;
  two[0].keys = false;
  CHECK(NowPlayingOwner(two, 2) == 2);
  // A sound that cannot be paused never takes it, however new.
  CHECK(NowPlayingOwner({{.id = 1, .controllable = true, .held = true, .keys = true, .started = 1},
                         {.id = 2, .playing = true, .sustained = true, .started = 9}},
                        1) == 1);
  // Beside a Favorite: what plays, or is paused in a track, and can be paused.
  using crescent::FavoriteShowsMedia;
  CHECK(FavoriteShowsMedia(/*playing=*/true, /*controllable=*/true, /*has_track=*/false));
  CHECK(FavoriteShowsMedia(false, true, true));
  CHECK(!FavoriteShowsMedia(false, true, false));
  CHECK(!FavoriteShowsMedia(true, false, true));
  // Paused while not visited holds (from a card, in another window, or by
  // the page); paused in front of you doesn't; a visit while paused lets go;
  // playing again releases the hold; no change keeps it.
  using crescent::HoldsPausedCard;
  CHECK(HoldsPausedCard(/*was_playing=*/true, /*playing=*/false, /*was_visited=*/false, /*visited=*/false,
                        /*held=*/false));
  CHECK(!HoldsPausedCard(true, false, /*was_visited=*/true, /*visited=*/true, false));
  CHECK(!HoldsPausedCard(false, false, /*was_visited=*/false, /*visited=*/true, /*held=*/true));
  CHECK(!HoldsPausedCard(false, /*playing=*/true, false, false, /*held=*/true));
  CHECK(HoldsPausedCard(false, false, false, false, /*held=*/true));
  CHECK(!HoldsPausedCard(false, false, false, false, /*held=*/false));
  // A dismissed card stays away through a short gap and returns when the tab
  // plays again after a rest.
  const auto stays = [](bool was_playing, bool playing, bool rested, bool dismissed) {
    return crescent::StaysDismissed(was_playing, playing, rested, /*was_visited=*/false, /*visited=*/false, dismissed);
  };
  CHECK(stays(/*was_playing=*/true, /*playing=*/true, /*rested=*/false, true));
  CHECK(stays(true, false, false, true));
  CHECK(stays(/*was_playing=*/false, /*playing=*/true, /*rested=*/false, true));
  CHECK(!stays(/*was_playing=*/false, /*playing=*/true, /*rested=*/true, true));
  CHECK(!stays(false, true, true, false));
  // It returns too once the person has gone to the tab, playing or paused; not
  // for being there already, nor for leaving it.
  for (bool playing : {false, true}) {
    CHECK(!crescent::StaysDismissed(playing, playing, false, /*was_visited=*/false, /*visited=*/true, true));
    CHECK(crescent::StaysDismissed(playing, playing, false, /*was_visited=*/true, /*visited=*/true, true));
    CHECK(crescent::StaysDismissed(playing, playing, false, /*was_visited=*/true, /*visited=*/false, true));
    CHECK(!crescent::StaysDismissed(playing, playing, false, false, true, /*dismissed=*/false));
  }
  CHECK(crescent::NowPlayingTitle(u"", u"Radio – Tab") == u"Radio – Tab");
  CHECK(crescent::NowPlayingTitle(u"Song", u"Radio – Tab") == u"Song");
  CHECK(crescent::NowPlayingSubtitle(u"", u"example.com") == u"example.com");
  CHECK(crescent::NowPlayingSubtitle(u"Artist", u"example.com") == u"Artist");
  // Go to Tab, from the window whose card was pressed.
  using crescent::NowPlayingWay;
  using crescent::NowPlayingWayTo;
  CHECK(NowPlayingWayTo({.there = true, .this_window = true, .can_hand_over = true}) == NowPlayingWay::kHere);  // another Space, a Favorite: the same
  CHECK(NowPlayingWayTo({.there = true, .can_hand_over = true}) == NowPlayingWay::kOtherWindow);                 // on the screen, whichever Profile's
  CHECK(NowPlayingWayTo({.there = true, .hidden = true, .can_hand_over = true}) == NowPlayingWay::kHandOver);
  CHECK(NowPlayingWayTo({.there = true, .hidden = true}) == NowPlayingWay::kShowHidden);
  CHECK(NowPlayingWayTo({.this_window = true, .can_hand_over = true}) == NowPlayingWay::kNowhere);               // it has closed since
  // A tab that was unloaded or put to sleep since is not the page that played: it is neither opened nor woken.
  CHECK(NowPlayingWayTo({.there = true, .unloaded = true, .this_window = true}) == NowPlayingWay::kNowhere);
  CHECK(NowPlayingWayTo({.there = true, .unloaded = true, .hidden = true, .can_hand_over = true}) == NowPlayingWay::kNowhere);
  // Buttons: Pause alone, with the track buttons round it once the page handles one, dim where it does not.
  using crescent::LayOutNowPlaying;
  using crescent::NowPlayingLayout;
  using Button = crescent::NowPlayingButton;
  CHECK(LayOutNowPlaying({}) == NowPlayingLayout{});
  CHECK(LayOutNowPlaying({.controllable = true}) == (NowPlayingLayout{.transport = {{Button::kPlayPause, true}}}));
  CHECK(LayOutNowPlaying({.controllable = true, .previous_track = true, .next_track = true}) ==
        (NowPlayingLayout{.transport = {{Button::kPreviousTrack, true}, {Button::kPlayPause, true}, {Button::kNextTrack, true}}}));
  CHECK(LayOutNowPlaying({.controllable = true, .next_track = true}) ==
        (NowPlayingLayout{.transport = {{Button::kPreviousTrack, false}, {Button::kPlayPause, true}, {Button::kNextTrack, true}}}));
  // Between tracks they keep their places.
  CHECK(LayOutNowPlaying({}, /*had_tracks=*/true) ==
        (NowPlayingLayout{.transport = {{Button::kPreviousTrack, false}, {Button::kPlayPause, false}, {Button::kNextTrack, false}}}));
  // In picture-in-picture, the button leaves it; entering alone doesn't count.
  CHECK(LayOutNowPlaying({.controllable = true, .enter_picture_in_picture = true}).picture_in_picture);
  CHECK(LayOutNowPlaying({.controllable = true, .exit_picture_in_picture = true, .in_picture_in_picture = true}).picture_in_picture);
  CHECK(!LayOutNowPlaying({.controllable = true, .enter_picture_in_picture = true, .in_picture_in_picture = true}).picture_in_picture);
  CHECK(!LayOutNowPlaying({.controllable = true, .exit_picture_in_picture = true}).picture_in_picture);

  using crescent::kNowPlayingShownFraction;
  using crescent::NowPlayingProgressInterval;
  using crescent::NowPlayingSeekable;
  using crescent::NowPlayingTime;
  using crescent::UncoveredFraction;
  // A page behind other windows: how much of it shows.
  const gfx::Rect page(100, 100, 400, 300);
  CHECK(UncoveredFraction(page, {}) == 1.0);
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 1000, 1000)}) == 0.0);
  CHECK(UncoveredFraction(gfx::Rect(), {}) == 0.0);
  // The left half covered, then the left three quarters by two windows.
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 300, 1000)}) == 0.5);
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 300, 1000), gfx::Rect(250, 0, 150, 1000)}) == 0.25);
  // Overlapping covers count once; a window beside the page covers none of it.
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 300, 1000), gfx::Rect(0, 0, 300, 1000)}) == 0.5);
  CHECK(UncoveredFraction(page, {gfx::Rect(600, 0, 300, 1000)}) == 1.0);
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 300, 1000)}) >= kNowPlayingShownFraction);
  CHECK(UncoveredFraction(page, {gfx::Rect(0, 0, 360, 1000)}) < kNowPlayingShownFraction);

  // The seek bar: only a known, finite length the page lets Crescent seek.
  CHECK(NowPlayingSeekable(true, 225));
  CHECK(!NowPlayingSeekable(false, 225));
  CHECK(!NowPlayingSeekable(true, 0));
  CHECK(!NowPlayingSeekable(true, std::numeric_limits<double>::infinity()));
  CHECK(!NowPlayingSeekable(true, std::nan("")));
  CHECK(NowPlayingTime(0) == u"0:00");
  CHECK(NowPlayingTime(5.9) == u"0:05");
  CHECK(NowPlayingTime(65) == u"1:05");
  CHECK(NowPlayingTime(600) == u"10:00");
  CHECK(NowPlayingTime(3725) == u"1:02:05");
  CHECK(NowPlayingTime(-3) == u"0:00");
  CHECK(NowPlayingTime(std::numeric_limits<double>::infinity()) == u"0:00");
  // What is left: with what has played, the whole length, whatever the fractions.
  CHECK(crescent::NowPlayingTimeLeft(61.4, 212.2) == u"-2:31");
  CHECK(crescent::NowPlayingTimeLeft(0, 65) == u"-1:05");
  CHECK(crescent::NowPlayingTimeLeft(70, 65) == u"-0:00");
  CHECK(crescent::NowPlayingTimeLeft(-1, 3725.9) == u"-1:02:05");
  // About a pixel a step, between a quarter of a second and a second.
  CHECK(NowPlayingProgressInterval(150, 150) == 1.0);
  CHECK(NowPlayingProgressInterval(75, 150) == 0.5);
  CHECK(NowPlayingProgressInterval(10, 150) == 0.25);
  CHECK(NowPlayingProgressInterval(3600, 150) == 1.0);
  CHECK(NowPlayingProgressInterval(60, 0) == 1.0);
  std::cout << "NOW_PLAYING_PASS\n";
}

// The sidebar's cards are the Space's own colour, moved in lightness until they stand out, on every theme, light or dark, and their text reads
// (crescent/sidebar_card_look.h).
void SidebarCardLooks() {
  using namespace crescent;
  using themecolor::Contrast;
  int looks = 0;
  const auto check = [&looks](const ThemeSettings& settings, const std::string& what) {
    for (bool dark : {false, true}) {
      ThemeSettings chosen = settings;
      chosen.chosen_scheme = dark ? ThemeScheme::kDark : ThemeScheme::kLight;
      for (bool more : {false, true}) {
        const ThemeTokens tokens = AdjustThemeForAccessibility(ResolveTheme(chosen, dark), false, more);
        for (double place : {0.0, kFavoritesPlace, 0.5, kNowPlayingPlace}) {
          const PrismColor sidebar = SidebarColourAt(tokens, place);
          const SidebarCardLook look = SidebarCardLookOn(tokens, place);
          CHECK_GE(Contrast(look.surface, sidebar), more ? 2.0 : 1.33) << what << " " << dark << " " << place;
          CHECK_GE(Contrast(look.ink, look.surface), 4.5) << what << " " << dark << " " << place;
          CHECK_GE(Contrast(look.dim, look.surface), 4.0) << what << " " << dark << " " << place;
          // In between: never as far from the sidebar as a black or white box would be.
          if (!more) CHECK_LE(Contrast(look.surface, sidebar), 2.2) << what << " " << dark << " " << place;
          // The Space's hue: the same way round the wheel, where there is a colour to speak of.
          const auto a = sidebar_card_internal::ToLab(sidebar), b = sidebar_card_internal::ToLab(look.surface);
          if (std::hypot(a.a, a.b) > 0.02) {
            const double same = (a.a * b.a + a.b * b.b) / (std::hypot(a.a, a.b) * std::hypot(b.a, b.b));
            CHECK_GT(same, 0.97) << what << " " << dark << " " << place;
          }
          ++looks;
        }
      }
    }
  };
  for (Theme theme : kAllThemes) {
    std::vector<std::string> presets{""};
    for (const auto& preset : ThemePresets(theme)) presets.push_back(preset.id);
    for (const auto& preset : presets) {
      ThemeSettings settings;
      settings.theme = theme;
      settings.preset = preset;
      check(settings, std::string(ThemeId(theme)) + " " + preset);
    }
  }
  // Colours the person picked: saturated, grey, near black and near white, and two at once.
  for (PrismColor picked : {0xFFFF0000u, 0xFF00C853u, 0xFF2962FFu, 0xFFFFEB3Bu, 0xFF808080u, 0xFF050507u, 0xFFFDFDFDu}) {
    ThemeSettings settings;
    settings.theme = Theme::kAfterglow;
    settings.custom1 = picked;
    check(settings, "picked");
    settings.custom2 = 0xFF6200EAu;
    settings.custom3 = 0xFFFF6D00u;
    check(settings, "picked three");
  }
  CHECK_GT(looks, 400);
  // A light Space's card is deeper than the sidebar, a dark one's lighter.
  ThemeSettings rose;
  rose.theme = Theme::kAfterglow;
  rose.preset = "rose";
  rose.chosen_scheme = ThemeScheme::kLight;
  ThemeTokens tokens = ResolveTheme(rose, false);
  CHECK_LT(themecolor::Luminance(SidebarCardLookOn(tokens, 1).surface), themecolor::Luminance(SidebarColourAt(tokens, 1)));
  rose.chosen_scheme = ThemeScheme::kDark;
  tokens = ResolveTheme(rose, true);
  CHECK_GT(themecolor::Luminance(SidebarCardLookOn(tokens, 1).surface), themecolor::Luminance(SidebarColourAt(tokens, 1)));
  // Three colours: the middle one is met half way down.
  tokens.sidebar_middle = 0xFF123456u;
  CHECK_EQ(SidebarColourAt(tokens, 0.5), 0xFF123456u);
  CHECK_EQ(SidebarColourAt(tokens, 0), tokens.sidebar_top);
  CHECK_EQ(SidebarColourAt(tokens, 1), tokens.sidebar_bottom);
  std::cout << "SIDEBAR_CARD_LOOK_PASS\n";
}

// The notes over the icon of a Favorite that plays (crescent/playing_notes.h).
void PlayingNoteRules() {
  using namespace crescent;
  CHECK(ShowsPlayingNotes(true, false, true));
  CHECK(!ShowsPlayingNotes(true, false, false));  // it stopped, or is muted
  CHECK(!ShowsPlayingNotes(true, true, true));    // the collapsed sidebar
  CHECK(!ShowsPlayingNotes(false, false, true));  // no Favorite
  // Reduced motion: one note, the same at every moment.
  const auto still = PlayingNotesAt(0, true), later = PlayingNotesAt(7.3, true);
  CHECK(still[0].alpha == 1 && still[1].alpha == 0);
  CHECK(still[0].x == later[0].x && still[0].y == later[0].y);
  // Both rise, fade in and out, stay in their room, and are never both gone once the second has begun.
  float last = 100;
  for (int i = 0; i <= 200; ++i) {
    const double seconds = kPlayingNotesPeriod * i / 200;
    const auto notes = PlayingNotesAt(seconds + kPlayingNotesPeriod, false);
    for (const PlayingNote& note : notes) {
      CHECK(note.alpha >= 0 && note.alpha <= 1);
      CHECK(note.x - 2.3f * note.scale >= 0 && note.x + 4.6f * note.scale <= kPlayingNotesWidth) << note.x;
      CHECK(note.y - 8 * note.scale >= 0 && note.y + 1.7f * note.scale <= kPlayingNotesHeight) << note.y;
    }
    CHECK_GT(notes[0].alpha + notes[1].alpha, 0.5f);
    if (i > 0 && i < 200) {
      CHECK_LE(notes[0].y, last);
      last = notes[0].y;
    }
  }
  CHECK_EQ(PlayingNotesAt(0.1, false)[1].alpha, 0);  // the second waits for its turn
  std::cout << "PLAYING_NOTES_PASS\n";
}

// The card beside a tab's row (crescent/row_card_policy.h).
void RowCard() {
  using namespace crescent;
  using base::Milliseconds;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  const HoverIntentTiming timing = RowCardTiming(false);
  CHECK_EQ(HoverShowDelay(false, std::nullopt, t0, timing), base::Seconds(1));
  CHECK_EQ(HoverShowDelay(true, std::nullopt, t0, timing), Milliseconds(120));       // from one row to the next
  CHECK_EQ(HoverShowDelay(false, t0 - Milliseconds(300), t0, timing), Milliseconds(120));
  CHECK_EQ(HoverShowDelay(false, t0 - Milliseconds(500), t0, timing), base::Seconds(1));
  CHECK_EQ(HoverShowDelay(false, std::nullopt, t0, RowCardTiming(true)), Milliseconds(500));  // icons alone
  // From the row into the card, which stands to the right of it: not closed on the way. Elsewhere: soon.
  const gfx::RectF card(230, 100, 232, 96);
  HoverLeaveTracker leave(timing);
  leave.Inside(gfx::PointF(150, 115));
  CHECK(!leave.Outside(gfx::PointF(226, 135), card, t0));
  CHECK(!leave.Outside(gfx::PointF(228, 140), card, t0 + Milliseconds(300)));  // slow, but nearer
  CHECK(!leave.Outside(gfx::PointF(228, 140), card, t0 + Milliseconds(600)));
  CHECK(leave.Outside(gfx::PointF(228, 140), card, t0 + Milliseconds(650)));   // it stopped short of it
  leave.Inside(gfx::PointF(150, 115));
  CHECK(!leave.Outside(gfx::PointF(150, 240), card, t0));
  CHECK(leave.Outside(gfx::PointF(150, 240), card, t0 + Milliseconds(160)));
  // Opens only for a pointer that rests on the row of a window in front, with nothing else going on.
  const RowCardMoment quiet{.pointer_on_row = true, .window_in_front = true};
  CHECK(RowCardMayOpen(quiet));
  CHECK(!RowCardMayOpen({.window_in_front = true}));
  CHECK(!RowCardMayOpen({.pointer_on_row = true}));
  for (bool RowCardMoment::* busy : {&RowCardMoment::dragging, &RowCardMoment::menu_open, &RowCardMoment::renaming, &RowCardMoment::bar_open}) {
    RowCardMoment now = quiet;
    now.*busy = true;
    CHECK(!RowCardMayOpen(now));
  }
  // Which buttons act.
  const auto acts = [](const RowCardFacts& facts) {
    std::string out;
    for (RowCardButton button : kRowCardButtons) out += RowCardButtonActs(button, facts) ? '1' : '0';
    return out;
  };
  CHECK_EQ(acts({.has_link = true}), "1111");
  CHECK_EQ(acts({.pinned = true, .has_link = true}), "1111");
  CHECK_EQ(acts({.split = true, .has_link = true}), "1011");
  CHECK_EQ(acts({.split = true, .has_link = true, .split_view = RowSplit::kFull}), "1001");
  CHECK_EQ(acts({.pinned = true, .asleep = true, .has_link = true}), "0011");
  CHECK_EQ(acts({}), "1110");
  // Split View: any row, but for a split view that is full and a pin with no page to copy. What is dim says why.
  CHECK(RowSplitFor(/*pinned=*/false, /*has_address=*/true, /*pages=*/1, kMaxSplitPanes) == RowSplit::kYes);
  CHECK(RowSplitFor(false, /*has_address=*/false, 1, kMaxSplitPanes) == RowSplit::kYes);
  CHECK(RowSplitFor(true, true, 1, kMaxSplitPanes) == RowSplit::kYes && RowSplitFor(true, true, 3, kMaxSplitPanes) == RowSplit::kYes);
  CHECK(RowSplitFor(true, /*has_address=*/false, 1, kMaxSplitPanes) == RowSplit::kNoAddress);
  for (bool pinned : {false, true}) CHECK(RowSplitFor(pinned, true, kMaxSplitPanes, kMaxSplitPanes) == RowSplit::kFull);
  for (RowSplit split : {RowSplit::kYes, RowSplit::kFull, RowSplit::kNoAddress})
    CHECK_EQ(std::u16string(RowSplitProblem(split)).empty(), split == RowSplit::kYes);
  CHECK(std::u16string(RowCardButtonName(RowCardButton::kPin, true)) == u"Unpin");
  CHECK(std::u16string(RowCardButtonName(RowCardButton::kPin, false)) == u"Pin");
  std::cout << "ROW_CARD_PASS\n";
}

void StartPage() {
  using namespace crescent;
  // Where a new tab goes, and what counts as an empty one.
  CHECK(IsStartPageURL(GURL("chrome://crescent-start/")));
  CHECK(IsStartPageURL(GURL("chrome://crescent-start/?mono")));
  CHECK(!IsStartPageURL(GURL("https://crescent-start/")));
  CHECK(!IsStartPageURL(GURL("chrome://newtab/")));
  for (const char* url : {"chrome://newtab/", "chrome://new-tab-page/",
                          "chrome://new-tab-page-third-party/", "chrome://crescent-start/"})
    CHECK(IsNewTabPageURL(GURL(url)));
  CHECK(!IsNewTabPageURL(GURL("chrome://settings/")));
  CHECK(!IsNewTabPageURL(GURL("https://newtab/")));
  // Owner decision 2026-12-06: no setting, pref or window kind brings back a page with a logo or a search field.
  // Only the developer switch asks for Chromium's page, and it is off here.
  CHECK(!StockNewTabPageRequested());
  CHECK(IsBlankStartPageURL(GURL(kStartPageBlankURL)));
  CHECK(IsStartPageURL(GURL(kStartPageBlankURL)) && IsNewTabPageURL(GURL(kStartPageBlankURL)));

  // The field is as wide as the command bar over the same page.
  CHECK_EQ(CommandBarWidthFor(1200), 720);
  CHECK_EQ(CommandBarWidthFor(500), 476);
  CHECK_EQ(CommandBarWidthFor(250), 226);
  CHECK_EQ(CommandBarWidthFor(100), 160);

  CHECK_EQ(StartPageCss(0xFF112233u), "#112233");
  CHECK_EQ(StartPageCss(0x80FFFFFFu), "rgba(255, 255, 255, 0.502)");
  constexpr PrismColor kDarkGrey = PrismRGB(0x20, 0x20, 0x20), kPale = PrismRGB(0xF0, 0xF0, 0xF0);
  CHECK_EQ(StartPageReadable(kPale, kDarkGrey, kDarkGrey), kPale);
  CHECK_EQ(StartPageReadable(PrismRGB(0x40, 0x40, 0x40), kDarkGrey, kDarkGrey), PrismRGB(0xFF, 0xFF, 0xFF));
  CHECK_EQ(StartPageReadable(PrismRGB(0xD0, 0xD0, 0xD0), kPale, kPale), PrismRGB(0x00, 0x00, 0x00));
  // A focus ring needs 3:1, not 4.5:1.
  CHECK_EQ(StartPageReadable(PrismRGB(0x80, 0x80, 0x80), kDarkGrey, kDarkGrey, 3.0), PrismRGB(0x80, 0x80, 0x80));

  // Pasted text becomes one line; a typed character passes as it is.
  CHECK(StartPageBarText(u"g") == u"g");
  CHECK(StartPageBarText(u"  two\n words\t\r here ") == u"two words here");
  CHECK(StartPageBarText(u"\n\t ").empty());
  CHECK(StartPageBarText(std::u16string(3000, u'a')).size() == kStartPageMaxText);
  std::u16string emoji(kStartPageMaxText - 1, u'a');
  emoji += u"\U0001F319";  // a surrogate pair across the limit
  CHECK(StartPageBarText(emoji).size() == kStartPageMaxText - 1);

  // Every theme, preset and scheme: the Space name and notice read at 4.5:1
  // over the whole page, and the placeholder over the field (the page itself draws neither).
  int looks = 0;
  for (Theme theme : kAllThemes) {
    std::vector<std::string> presets{""};
    for (const auto& preset : ThemePresets(theme)) presets.push_back(preset.id);
    for (const auto& preset : presets) {
      for (bool dark : {false, true}) {
        for (AppearanceMode mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
          ThemeSettings settings;
          settings.theme = theme;
          settings.preset = preset;
          settings.prism_mode = mode;
          settings.chosen_scheme = dark ? ThemeScheme::kDark : ThemeScheme::kLight;
          const ThemeTokens tokens = ResolveTheme(settings, dark);
          const StartPageLook look = StartPageLookFor(tokens, AppearanceAccent(mode));
          CHECK_EQ(themecolor::A(look.top), 0xFFu);
          CHECK_EQ(themecolor::A(look.bottom), 0xFFu);
          CHECK_GE(themecolor::Contrast(look.text, look.top), 4.5);
          CHECK_GE(themecolor::Contrast(look.text, look.bottom), 4.5);
          const PrismColor field = OpaqueOver(
              themecolor::Mix(look.top, look.bottom, kCommandBarCenterFraction), look.panel);
          CHECK_GE(themecolor::Contrast(look.placeholder, field), 4.5);
          CHECK_GE(themecolor::Contrast(look.accent, field), 3.0);
          CHECK_EQ(look.chamfer, tokens.panel_chamfer);
          ++looks;
        }
      }
    }
  }
  CHECK_GT(looks, 40);
  std::cout << "START_PAGE_PASS\n";
}

// Tabs on top: a split view's one handle (crescent/split_handle.h).
void SplitHandle() {
  using crescent::SplitRowButton;
  // A part keeps its picture at its narrowest; the front split view's parts
  // keep their close buttons too.
  CHECK_EQ(crescent::SplitPartMinimumWidth(false), crescent::kSplitPartMinWidth);
  CHECK_EQ(crescent::SplitPartMinimumWidth(true), crescent::kSplitPartCloseWidth);
  CHECK_LT(crescent::kSplitPartMinWidth, crescent::kSplitPartCloseWidth);
  CHECK_LT(crescent::kSplitPartCloseWidth, crescent::kSplitPartWidth);
  // That narrowest front part holds the picture and the strip's 16 DIP close
  // button inside a part's padding (up to 37 DIP).
  CHECK(crescent::SplitPartShowsIn({.width = crescent::kSplitPartCloseWidth - 37, .favicon = true, .may_close = true,
                                    .in_front = true},
                                   {.close = 16})
            .close);
  // Room for the handle's button: always for a pinned split view, and when the
  // handle takes what it likes; a Today one only while every part stays 76 wide
  // beside it; none without a button.
  CHECK(crescent::SplitHandleHasButtonRoom(SplitRowButton::kClose, true, 80, 4, 18));
  CHECK(crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, true, 80, 4, 18));
  CHECK(crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, -1, 4, 18));
  CHECK(!crescent::SplitHandleHasButtonRoom(SplitRowButton::kNone, true, 900, 2, 18));
  CHECK(!crescent::SplitHandleHasButtonRoom(SplitRowButton::kNone, false, -1, 2, 18));
  // Two parts of 76 overlapping by 18, and 18 for the button: 152.
  CHECK(crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, 152, 2, 18));
  CHECK(!crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, 151, 2, 18));
  CHECK(crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, 268, 4, 18));
  CHECK(!crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, 267, 4, 18));
  CHECK(!crescent::SplitHandleHasButtonRoom(SplitRowButton::kArchive, false, 400, 0, 18));
  // The parts fill the handle exactly, whatever their number: n of them overlap
  // n - 1 times. The last takes the remainder and the button's room.
  CHECK(crescent::SplitPartWidths(334, 2, 18, 0) == std::vector<int>({176, 176}));
  CHECK(crescent::SplitPartWidths(614, 4, 18, 0) == std::vector<int>({167, 167, 167, 167}));
  CHECK(crescent::SplitPartWidths(650, 4, 18, 0) == std::vector<int>({176, 176, 176, 176}));
  CHECK(crescent::SplitPartWidths(668, 4, 18, 18) == std::vector<int>({176, 176, 176, 194}));
  CHECK(crescent::SplitPartWidths(495, 3, 18, 0) == std::vector<int>({177, 177, 177}));
  CHECK(crescent::SplitPartWidths(497, 3, 18, 0) == std::vector<int>({177, 177, 179}));
  CHECK(crescent::SplitPartWidths(100, 1, 18, 0) == std::vector<int>({100}));
  CHECK(crescent::SplitPartWidths(100, 0, 18, 18).empty());
  CHECK(crescent::SplitPartWidths(0, 2, 18, 40) == std::vector<int>({0, 40}));
  // The pinned tabs' room: what the Today tabs leave of the strip, or else half
  // of it, less where that would make the Today tabs scroll. The pinned parts:
  // full while they fit it, then an even share, then the picture alone.
  CHECK_EQ(crescent::SplitPinnedBudget(1000, 300, 100, 18), 718);
  CHECK_EQ(crescent::SplitPinnedBudget(1000, 900, 100, 18), 500);
  CHECK_EQ(crescent::SplitPinnedBudget(1000, 900, 700, 18), 318);
  CHECK_EQ(crescent::SplitPinnedBudget(1000, 2000, 1500, 18), 0);
  CHECK_EQ(crescent::SplitPinnedBudget(1000, 0, 0, 18), 1000);
  CHECK_EQ(crescent::SplitPinnedBudget(0, 300, 100, 18), 0);
  CHECK_EQ(crescent::SplitPinnedBudget(-5, 0, 0, 18), 0);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(480, 0, 2, 55), crescent::kSplitPinnedPartWidth);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(480, 100, 4, 55), 95);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(100 + 4 * 88, 100, 4, 55), 88);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(100 + 4 * 88 - 1, 100, 4, 55), 55);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(240, 500, 4, 55), 55);
  // No budget yet is not an empty one: a strip the Today tabs fill leaves pictures.
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(-1, 0, 4, 55), crescent::kSplitPinnedPartWidth);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(0, 0, 4, 55), 55);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(0, -36, 4, 55), 55);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(crescent::SplitPinnedBudget(500, 2000, 700, 18), -36, 4, 55), 55);
  CHECK_EQ(crescent::SplitPinnedPartWidthFor(480, 0, 0, 55), crescent::kSplitPinnedPartWidth);

  const crescent::SplitPartSizes sizes;
  const auto part = [&](int width, bool may_close, bool in_front, bool alert = false, bool favicon = true) {
    return crescent::SplitPartShowsIn(
        {.width = width, .favicon = favicon, .alert = alert, .may_close = may_close, .in_front = in_front}, sizes);
  };
  // Wide: picture, name and, where allowed, the page's close button.
  auto shows = part(120, true, false);
  CHECK(shows.icon && shows.title && shows.close && !shows.alert && !shows.centered);
  shows = part(120, false, true);
  CHECK(shows.icon && shows.title && !shows.close && !shows.centered);
  // 66 is the narrowest with a name beside a close button (16 + 8 + 24 + 4 + 14).
  shows = part(66, true, false);
  CHECK(shows.icon && shows.title && shows.close);
  // Narrower, the page in front keeps its button, another its name.
  shows = part(65, true, false);
  CHECK(shows.icon && shows.title && !shows.close);
  shows = part(65, true, true);
  CHECK(shows.icon && !shows.title && shows.close && !shows.centered);
  shows = part(34, true, true);
  CHECK(shows.icon && !shows.title && shows.close);
  // A button never takes the picture's place.
  shows = part(33, true, true);
  CHECK(shows.icon && !shows.close && shows.centered);
  // 48 is the narrowest with a name (16 + 8 + 24).
  shows = part(48, false, false);
  CHECK(shows.icon && shows.title);
  shows = part(47, false, false);
  CHECK(shows.icon && !shows.title && shows.centered);
  // At the narrowest the picture stays, in the middle, however little room.
  for (int width : {15, 3, 0, -4}) {
    shows = part(width, true, true);
    CHECK(shows.icon && shows.centered && !shows.close && !shows.title);
    shows = part(width, false, false, /*alert=*/true);
    CHECK(shows.alert && !shows.icon && shows.centered);
  }
  // The sound or camera mark: before the icon where one fits, beside it where
  // both do, and the close button only once both and it fit.
  shows = part(20, false, false, true);
  CHECK(shows.alert && !shows.icon);
  shows = part(36, false, false, true);
  CHECK(shows.alert && shows.icon && !shows.title && !shows.centered);
  shows = part(53, true, true, true);
  CHECK(shows.alert && shows.icon && !shows.close);
  shows = part(54, true, true, true);
  CHECK(shows.alert && shows.icon && shows.close);
  shows = part(85, true, false, true);
  CHECK(shows.alert && shows.icon && shows.title && !shows.close);
  shows = part(86, true, false, true);
  CHECK(shows.alert && shows.icon && shows.title && shows.close);
  // Without a picture the name stands alone, and nothing is centred when there
  // is nothing to draw.
  shows = part(40, false, false, false, /*favicon=*/false);
  CHECK(shows.title && !shows.icon);
  shows = part(10, false, false, false, false);
  CHECK(!shows.title && !shows.icon && !shows.alert && !shows.centered);

  // Parts meet on their inner sides only, and a lone tab on none.
  using crescent::SplitPartJoinsFor;
  CHECK(!SplitPartJoinsFor(true, true, false).left && SplitPartJoinsFor(true, true, false).right);
  CHECK(SplitPartJoinsFor(true, false, false).left && SplitPartJoinsFor(true, false, false).right);
  CHECK(SplitPartJoinsFor(true, false, true).left && !SplitPartJoinsFor(true, false, true).right);
  CHECK(!SplitPartJoinsFor(true, true, true).left && !SplitPartJoinsFor(true, true, true).right);
  CHECK(!SplitPartJoinsFor(false, false, false).left && !SplitPartJoinsFor(false, false, false).right);

  // A keyboard move to an end takes the whole split view: its first page lands
  // where all of them fit.
  CHECK_EQ(crescent::SplitEndIndex(/*to_start=*/true, 2, 9, 3), 2);
  CHECK_EQ(crescent::SplitEndIndex(false, 2, 9, 3), 6);
  CHECK_EQ(crescent::SplitEndIndex(false, 0, 4, 4), 0);

  // A single tab's keyboard step: at the edge of its section, past a tab of
  // another Space with the tab strip's own move, else beside the row next to it.
  using crescent::TabStep;
  using crescent::TabStepFor;
  CHECK(TabStepFor(/*has_neighbour=*/false, /*same_section=*/false, /*neighbour_in_space=*/false) == TabStep::kAtEdge);
  CHECK(TabStepFor(true, false, true) == TabStep::kAtEdge);
  CHECK(TabStepFor(true, false, false) == TabStep::kAtEdge);
  CHECK(TabStepFor(true, true, false) == TabStep::kPastHidden);
  CHECK(TabStepFor(true, true, true) == TabStep::kBeside);
  // A group's move goes past all of what is next to it.
  CHECK_EQ(crescent::GroupStepLength(/*group_tabs=*/3, /*split_pages=*/2), 3);
  CHECK_EQ(crescent::GroupStepLength(0, 2), 2);
  CHECK_EQ(crescent::GroupStepLength(0, 4), 4);
  CHECK_EQ(crescent::GroupStepLength(0, 0), 1);
  CHECK_EQ(crescent::GroupStepLength(1, 0), 1);
  std::cout << "SPLIT_HANDLE_PASS\n";
}

}  // namespace

void PageCapture() {
  using crescent::CaptureKind;
  // Notices: what was captured, where it went, and whether the page was cut.
  CHECK(crescent::CaptureNoticeText(CaptureKind::kArea, false) == u"Capture copied");
  CHECK(crescent::CaptureNoticeText(CaptureKind::kFullPage, false) == u"Full-page capture copied");
  CHECK_EQ(crescent::CaptureFileName(CaptureKind::kImage, 2), "image-2.png");
  CHECK(crescent::CaptureNoticeText(CaptureKind::kImage, true) == u"Image capture saved");
  // An image from the right-click menu is saved whole or refused, never scaled down: 12,000 x 12,000 (about 576 MB
  // decoded) is refused, and the limits are the page captures' own.
  CHECK(crescent::ImageWithinCaptureLimits(48, 32));
  CHECK(crescent::ImageWithinCaptureLimits(16000, 2000));  // exactly 32 million pixels
  CHECK(crescent::ImageWithinCaptureLimits(5656, 5656));
  CHECK(!crescent::ImageWithinCaptureLimits(12000, 12000));
  CHECK(!crescent::ImageWithinCaptureLimits(16001, 1));
  CHECK(!crescent::ImageWithinCaptureLimits(16000, 2001));
  CHECK(!crescent::ImageWithinCaptureLimits(0, 0));
  CHECK(!crescent::ImageWithinCaptureLimits(-1, 10));
  // The renderer's reply is checked before a bitmap is allocated: the numbers inside the limits and exactly 4 bytes a
  // pixel. A compromised renderer's huge size, short or long buffer, or overflowing numbers are refused.
  CHECK(crescent::CaptureReplyShapeValid(48, 32, 48 * 32 * 4));
  CHECK(crescent::CaptureReplyShapeValid(16000, 2000, 16000ull * 2000 * 4));  // exactly 32 million pixels
  CHECK(!crescent::CaptureReplyShapeValid(48, 32, 48 * 32 * 4 - 1));
  CHECK(!crescent::CaptureReplyShapeValid(48, 32, 48 * 32 * 4 + 1));
  CHECK(!crescent::CaptureReplyShapeValid(48, 32, 0));
  CHECK(!crescent::CaptureReplyShapeValid(12000, 12000, 12000ull * 12000 * 4));  // the buffer matches; the size does not
  CHECK(!crescent::CaptureReplyShapeValid(16001, 1, 16001ull * 4));
  CHECK(!crescent::CaptureReplyShapeValid(16000, 2001, 16000ull * 2001 * 4));
  CHECK(!crescent::CaptureReplyShapeValid(0, 10, 0));
  CHECK(!crescent::CaptureReplyShapeValid(-1, 10, 0));
  CHECK(!crescent::CaptureReplyShapeValid(10, -1, 40));
  CHECK(!crescent::CaptureReplyShapeValid(0x7fffffff, 0x7fffffff, 4));  // numbers that would overflow a 32-bit product
  CHECK(!crescent::CaptureReplyShapeValid(0x7fffffffll * 2, 2, 16));     // wider than int
  CHECK(!crescent::CaptureReplyShapeValid(65536, 65536, 0));             // 2^32 * 4 wraps a 32-bit count
  CHECK_EQ(crescent::CaptureFileName(CaptureKind::kArea, 1), "area-1.png");
  CHECK_EQ(crescent::CaptureFileName(CaptureKind::kFullPage, 12), "page-12.png");
  // The capture area: whole CSS pixels, each side within 16000 device pixels
  // and 32 million device pixels in all; empty or broken sizes capture nothing.
  const auto page = crescent::FullPageClipFor(1280.4, 3000, 1);
  CHECK(page && page->width == 1281 && page->height == 3000 && !page->cut);
  CHECK(crescent::CaptureNoticeText(CaptureKind::kFullPage, true, &*page) == u"Full-page capture saved");
  const auto retina = crescent::FullPageClipFor(1280.4, 3000, 2);
  CHECK(retina && retina->width == 1281 && retina->height == 3000 && !retina->cut);
  const auto tall = crescent::FullPageClipFor(1280, 50000, 2);  // the area budget: 32e6 / (1280 × 4)
  CHECK(tall && tall->width == 1280 && tall->height == 6250 && tall->cut);
  CHECK(crescent::CaptureNoticeText(CaptureKind::kFullPage, false, &*tall) ==
        u"Full-page capture copied (cut to 1280 × 6250 px)");
  const auto tall_1x = crescent::FullPageClipFor(1280, 50000, 1);  // the side limit
  CHECK(tall_1x && tall_1x->height == 16000 && tall_1x->cut);
  const auto wide = crescent::FullPageClipFor(20000, 100, 2);  // cut sideways too
  CHECK(wide && wide->width == 8000 && wide->height == 100 && wide->cut);
  for (const auto& [w, h, scale] : std::vector<std::tuple<double, double, double>>{
           {1280, 50000, 2}, {20000, 20000, 2}, {20000, 20000, 1}, {390, 100000, 3}, {16000, 16000, 1.5}}) {
    const auto clip = crescent::FullPageClipFor(w, h, scale);
    CHECK(clip && clip->width * scale <= crescent::kMaxCaptureSideDevicePixels &&
          clip->height * scale <= crescent::kMaxCaptureSideDevicePixels &&
          clip->width * clip->height * scale * scale <= crescent::kMaxCaptureDevicePixels);
  }
  CHECK(!crescent::FullPageClipFor(0, 100, 1) && !crescent::FullPageClipFor(100, -1, 1));
  CHECK(!crescent::FullPageClipFor(100, 100, 0) && !crescent::FullPageClipFor(100, 100, -2));
  CHECK(!crescent::FullPageClipFor(std::numeric_limits<double>::quiet_NaN(), 100, 1));
  CHECK(!crescent::FullPageClipFor(100, std::numeric_limits<double>::infinity(), 1));
  // Protocol messages and replies.
  const auto metrics = crescent::ParseProtocolReply(crescent::LayoutMetricsRequest(1));
  CHECK(metrics && metrics->id == 1);  // a request has an id, so it reads back
  const auto request = base::JSONReader::ReadDict(crescent::FullPageScreenshotRequest(2, *page), base::JSON_PARSE_RFC);
  CHECK(request && *request->FindString("method") == "Page.captureScreenshot");
  CHECK(*request->FindBoolByDottedPath("params.captureBeyondViewport"));
  CHECK_EQ(*request->FindIntByDottedPath("params.clip.height"), 3000);
  CHECK_EQ(*request->FindStringByDottedPath("params.format"), "png");
  const auto event = crescent::ParseProtocolReply(R"({"method":"Page.frameNavigated","params":{}})");
  CHECK(event && !event->id);  // an event, not a reply
  CHECK(!crescent::ParseProtocolReply("not json"));
  const auto failed = crescent::ParseProtocolReply(R"({"id":2,"error":{"code":-32000,"message":"x"}})");
  CHECK(failed && failed->id == 2 && failed->error);
  // The content size in DIPs: CSS pixels times the browser zoom; device
  // pixels ("contentSize") are never used.
  const auto layout = crescent::ParseProtocolReply(
      R"({"id":1,"result":{"contentSize":{"width":10,"height":20},"cssContentSize":{"width":800.5,"height":4000}}})");
  CHECK(layout && !layout->error);
  const auto size = crescent::ContentSizeOf(layout->result);
  CHECK(size && size->first == 800.5 && size->second == 4000);  // no zoom given: 100%
  for (const double zoom : {0.8, 1.25, 1.5}) {
    base::DictValue zoomed = layout->result.Clone();
    zoomed.Set("cssVisualViewport", base::DictValue().Set("zoom", zoom));
    const auto dips = crescent::ContentSizeOf(zoomed);
    CHECK(dips && dips->first == 800.5 * zoom && dips->second == 4000 * zoom);
    // At 125% a 1000 × 4000 CSS page is 1250 × 5000 DIPs, all of it captured
    // (at 1x; at 2x, 150% would be over the pixel budget and cut).
    const auto clip = crescent::FullPageClipFor(1000 * zoom, 4000 * zoom, 1);
    CHECK(clip && clip->width == static_cast<int>(std::ceil(1000 * zoom)) &&
          clip->height == static_cast<int>(std::ceil(4000 * zoom)) && !clip->cut);
  }
  base::DictValue bad_zoom = layout->result.Clone();
  bad_zoom.Set("cssVisualViewport", base::DictValue().Set("zoom", 0));
  CHECK(crescent::ContentSizeOf(bad_zoom)->first == 800.5);
  const auto old = crescent::ParseProtocolReply(R"({"id":1,"result":{"contentSize":{"width":10,"height":20}}})");
  CHECK(old && !crescent::ContentSizeOf(old->result));
  CHECK(!crescent::ContentSizeOf(base::DictValue()));
  const auto shot = crescent::ParseProtocolReply(R"({"id":2,"result":{"data":"iVBORw0K"}})");
  const auto png = crescent::ScreenshotPngOf(shot->result);
  CHECK(png && png->size() == 6 && (*png)[1] == 'P' && (*png)[2] == 'N' && (*png)[3] == 'G');
  CHECK(!crescent::ScreenshotPngOf(base::DictValue()));
  CHECK(!crescent::DecodeScreenshotData("") && !crescent::DecodeScreenshotData("not base64!"));
  CHECK(crescent::DecodeScreenshotData("iVBORw0K")->size() == 6);
  // Portrait mode: the page 720 DIPs wide on a card, saved through a panel.
  CHECK(crescent::CaptureNoticeText(CaptureKind::kPortrait, true) == u"Portrait capture saved");
  CHECK_EQ(crescent::CaptureFileName(CaptureKind::kPortrait, 3), "portrait-3.png");
  CHECK(crescent::CaptureSaveFailedText() == u"Couldn't save the capture");
  CHECK(crescent::CaptureBusyText() == u"Save the other capture first");
  {
    const auto at_1x = crescent::PortraitLayoutFor(1280, 3000, 1);
    CHECK(at_1x && at_1x->scale == 1 && at_1x->page_width == 720 && at_1x->page_height == 1688);
    CHECK(at_1x->canvas_width == 832 && at_1x->canvas_height == 1800 && at_1x->page_x == 56 && at_1x->page_y == 56);
    CHECK(at_1x->source_height == 3000 && !at_1x->cut && at_1x->radius == 12 && at_1x->shadow_sigma == 14);
    // A 2x display (or 1.5x) gets twice the pixels in the same proportions.
    for (const double scale : {1.5, 2.0, 3.0}) {
      const auto sharp = crescent::PortraitLayoutFor(2560, 6000, scale);
      CHECK(sharp && sharp->scale == 2 && sharp->page_width == 1440 && sharp->page_height == 3375);
      CHECK(sharp->canvas_width == 1664 && sharp->canvas_height == 3599 && sharp->shadow_drop == 24);
    }
    CHECK(crescent::PortraitLayoutFor(1280, 3000, 1.25)->scale == 1);
    // A very tall page is cut at the bottom, in its own proportions, so the
    // card never goes past the side limit.
    const auto tall_card = crescent::PortraitLayoutFor(1280, 50000, 1);
    CHECK(tall_card && tall_card->cut && tall_card->canvas_height == 16000 && tall_card->page_height == 15888);
    CHECK(tall_card->source_height == 28245 && tall_card->source_height < 50000);
    const auto tall_2x = crescent::PortraitLayoutFor(2560, 100000, 2);
    CHECK(tall_2x && tall_2x->cut && tall_2x->canvas_height == 16000 && tall_2x->canvas_width == 1664);
    // Just inside the limit: not cut.
    const auto edge = crescent::PortraitLayoutFor(720, 15888, 1);
    CHECK(edge && !edge->cut && edge->canvas_height == 16000 && edge->source_height == 15888);
    CHECK(crescent::PortraitLayoutFor(720, 15889, 1)->cut);
    // A small page is scaled up to the card, never to zero.
    const auto small = crescent::PortraitLayoutFor(300, 1, 1);
    CHECK(small && small->page_width == 720 && small->page_height == 3);
    CHECK(crescent::PortraitLayoutFor(1, 1, 1)->page_height == 720);
    CHECK(!crescent::PortraitLayoutFor(0, 100, 1) && !crescent::PortraitLayoutFor(100, 0, 1));
    CHECK(!crescent::PortraitLayoutFor(100, 100, 0) && !crescent::PortraitLayoutFor(100, 100, -1));
    CHECK(!crescent::PortraitLayoutFor(100, 100, std::numeric_limits<double>::quiet_NaN()));
    CHECK(!crescent::PortraitLayoutFor(100, 100, std::numeric_limits<double>::infinity()));
  }
  {
    // The card's colours: a Space's two ends stay; a flat look is pulled
    // toward the accent; alpha is dropped.
    const auto kept = crescent::PortraitBackdropFor(0xFF102030, 0xFF8040C0, 0xFFFFFFFF);
    CHECK(kept.top == 0xFF102030u && kept.bottom == 0xFF8040C0u);
    const auto flat = crescent::PortraitBackdropFor(0xFF000000, 0xFF000000, 0xFF4060C0);
    CHECK(flat.top == 0xFF000000u && flat.bottom == 0xFF1D2B56u);
    const auto near_flat = crescent::PortraitBackdropFor(0xFF101010, 0xFF121110, 0xFF4060C0);
    CHECK(near_flat.bottom != 0xFF121110u);
    CHECK(crescent::PortraitBackdropFor(0x80FF0000, 0x00001100, 0xFFFFFFFF).top == 0xFFFF0000u);
    CHECK(crescent::MixPortraitColor(0xFF000000, 0xFFFFFFFF, 0) == 0xFF000000u);
    CHECK(crescent::MixPortraitColor(0xFF000000, 0xFFFFFFFF, 100) == 0xFFFFFFFFu);
    // Prism's wash is that close together on purpose: the card takes its own two ends, violet to teal (graphite in Mono). Its Facets, a flat fill, do not count.
    for (const auto mode : {crescent::AppearanceMode::kSpectrum, crescent::AppearanceMode::kMono}) {
      crescent::ThemeSettings prism;
      prism.prism_mode = mode;
      const auto wash = crescent::ResolveTheme(prism, true);
      CHECK(crescent::ThemeIsColourWash(wash));
      const auto card = crescent::PortraitBackdropFor(wash.sidebar_top, wash.sidebar_bottom, wash.accent, crescent::ThemeIsColourWash(wash));
      CHECK(card.top == wash.sidebar_top && card.bottom == wash.sidebar_bottom);
      prism.chosen_texture = crescent::SidebarTexture::kFacets;
      const auto facets = crescent::ResolveTheme(prism, true);
      CHECK(!crescent::ThemeIsColourWash(facets) && !crescent::ThemeIsColourWash(crescent::AdjustThemeForAccessibility(facets, true, false)));
    }
    crescent::ThemeSettings eclipse;
    eclipse.theme = crescent::Theme::kEclipse;
    CHECK(!crescent::ThemeIsColourWash(crescent::ResolveTheme(eclipse, true)));
  }
  // The Save panel's suggested name.
  CHECK(crescent::PortraitFileName(u"My: Report/2026?") == u"My Report 2026 portrait.png");
  CHECK(crescent::PortraitFileName(u"  .hidden ") == u"hidden portrait.png");
  CHECK(crescent::PortraitFileName(u"invoice\u202Efdp.exe") == u"invoicefdp.exe portrait.png");  // no override
  CHECK(crescent::PortraitFileName(u"") == u"Page portrait.png");
  CHECK(crescent::PortraitFileName(u"///\t:: ") == u"Page portrait.png");
  CHECK(crescent::PortraitFileName(u"...") == u"Page portrait.png");
  CHECK(crescent::PortraitFileName(std::u16string(100, u'a')) == std::u16string(60, u'a') + u" portrait.png");
  // A pair of surrogates at the cut stays whole or goes whole.
  const std::u16string emoji_cut = std::u16string(59, u'a') + u"\U0001F600tail";
  CHECK(crescent::PortraitFileName(emoji_cut) == std::u16string(59, u'a') + u" portrait.png");
  CHECK(crescent::PortraitFileName(u"Tom's \"best\" page | 2026") == u"Tom's best page 2026 portrait.png");
  // A name Windows keeps for a device gets an underscore ("CON.example" is the console there).
  CHECK(crescent::PortraitFileName(u"CON.example") == u"_CON.example portrait.png");
  CHECK(crescent::PortraitFileName(u"com1.x") == u"_com1.x portrait.png");
  CHECK(crescent::PortraitFileName(u"Lpt9.net") == u"_Lpt9.net portrait.png");
  CHECK(crescent::PortraitFileName(u"CON") == u"CON portrait.png");          // "CON portrait" is no device
  CHECK(crescent::PortraitFileName(u"COM10.x") == u"COM10.x portrait.png");
  CHECK(crescent::PortraitFileName(u"console.log") == u"console.log portrait.png");
  CHECK(crescent::IsWindowsDeviceName(u"nul.txt") && crescent::IsWindowsDeviceName(u"AUX") &&
        crescent::IsWindowsDeviceName(u"PRN .x") && !crescent::IsWindowsDeviceName(u"COM0") &&
        !crescent::IsWindowsDeviceName(u"COM") && !crescent::IsWindowsDeviceName(u"a.con"));
  std::cout << "PAGE_CAPTURE_POLICY_PASS\n";
}

// A save to a path the person chose never goes through base::ImportantFileWriter, whose cleaner deletes old *.tmp
// files in the folders it has seen on Windows (user_file_save.h).
void UserFileSave() {
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  const base::FilePath target = dir.GetPath().AppendASCII("capture.png");
  const base::FilePath bystander = dir.GetPath().AppendASCII("draft.tmp");
  CHECK(base::WriteFile(bystander, "the person's own draft"));
  CHECK(crescent::SaveToUserPath(target, "first"));
  std::string read;
  CHECK(base::ReadFileToString(target, &read) && read == "first");
  // Replaced whole, an empty file is a file, and nothing else in the folder was touched or left behind.
  CHECK(crescent::SaveToUserPath(target, "second, longer"));
  CHECK(base::ReadFileToString(target, &read) && read == "second, longer");
  CHECK(crescent::SaveToUserPath(target, std::string_view()));
  CHECK(base::ReadFileToString(target, &read) && read.empty());
  CHECK(base::ReadFileToString(bystander, &read) && read == "the person's own draft");
  int files = 0;
  base::FileEnumerator list(dir.GetPath(), false, base::FileEnumerator::FILES);
  for (base::FilePath f = list.Next(); !f.empty(); f = list.Next()) ++files;
  CHECK_EQ(files, 2);  // capture.png and draft.tmp: no temporary file is left
#if BUILDFLAG(IS_POSIX)
  int mode = 0;
  CHECK(base::GetPosixFilePermissions(target, &mode));
  CHECK_EQ(mode & 0777, 0600);  // private to its owner, whatever the umask
#endif
  // A failure (a folder that is not there) writes nothing and says so.
  CHECK(!crescent::SaveToUserPath(dir.GetPath().AppendASCII("missing").AppendASCII("capture.png"), "x"));
  CHECK(!base::PathExists(dir.GetPath().AppendASCII("missing")));
  // A destination that cannot be replaced (a folder with that name) fails and leaves no temporary file.
  const base::FilePath blocked = dir.GetPath().AppendASCII("blocked");
  CHECK(base::CreateDirectory(blocked));
  CHECK(base::WriteFile(blocked.AppendASCII("inside"), "x"));
  CHECK(!crescent::SaveToUserPath(blocked, "x"));
  files = 0;
  base::FileEnumerator after(dir.GetPath(), false, base::FileEnumerator::FILES);
  for (base::FilePath f = after.Next(); !f.empty(); f = after.Next()) ++files;
  CHECK_EQ(files, 2);
  const auto count_files = [&dir] {
    int n = 0;
#if BUILDFLAG(IS_POSIX) || BUILDFLAG(IS_FUCHSIA)
    // SHOW_SYM_LINKS exists only where there are symbolic links (and the POSIX part of this test makes some).
    constexpr int kKinds = base::FileEnumerator::FILES | base::FileEnumerator::SHOW_SYM_LINKS;
#else
    constexpr int kKinds = base::FileEnumerator::FILES;
#endif
    base::FileEnumerator all(dir.GetPath(), false, kKinds);
    for (base::FilePath f = all.Next(); !f.empty(); f = all.Next()) ++n;
    return n;
  };
  // A payload just over one chunk (8 MiB) is written through the handle in two writes, whole and in order (a write
  // over INT_MAX fails, so an export is never written in one piece); so is one that a small chunk splits many times,
  // and a chunk of nothing is refused without leaving a file.
  const base::FilePath big = dir.GetPath().AppendASCII("export.json");
  std::string payload(crescent::kUserFileSaveChunkBytes + 1, 'x');
  for (size_t i = 0; i < payload.size(); i += 4099) payload[i] = static_cast<char>('a' + (i / 4099) % 26);
  CHECK(crescent::SaveToUserPath(big, payload));
  CHECK(base::ReadFileToString(big, &read) && read.size() == payload.size() && read == payload);
  CHECK(crescent::SaveToUserPath(big, "0123456789abcdef", crescent::UserFileMode::kPrivate, 5));
  CHECK(base::ReadFileToString(big, &read) && read == "0123456789abcdef");
  CHECK(crescent::SaveToUserPath(big, "0123456789", crescent::UserFileMode::kPrivate, 5));  // exactly two chunks
  CHECK(base::ReadFileToString(big, &read) && read == "0123456789");
  CHECK(!crescent::SaveToUserPath(big, "kept", crescent::UserFileMode::kPrivate, 0));
  CHECK(base::ReadFileToString(big, &read) && read == "0123456789");
  CHECK_EQ(count_files(), 3);  // capture.png, draft.tmp, export.json
  CHECK(base::DeleteFile(big));
#if BUILDFLAG(IS_POSIX)
  // The mode is put on the temporary file through its handle before it replaces the destination, never on the
  // destination by name afterwards. A new file, and every file saved as private, is owner only whatever the umask ...
  const base::FilePath shared = dir.GetPath().AppendASCII("shared.png");
  const mode_t old_umask = umask(0);
  CHECK(crescent::SaveToUserPath(shared, "new", crescent::UserFileMode::kKeepExisting));
  CHECK(base::GetPosixFilePermissions(shared, &mode));
  CHECK_EQ(mode & 0777, 0600);
  // ... a file that is replaced keeps its permissions (kept for a capture) ...
  CHECK(base::SetPosixFilePermissions(shared, 0640));
  CHECK(crescent::SaveToUserPath(shared, "again", crescent::UserFileMode::kKeepExisting));
  CHECK(base::ReadFileToString(shared, &read) && read == "again");
  CHECK(base::GetPosixFilePermissions(shared, &mode));
  CHECK_EQ(mode & 0777, 0640);
  // ... one that is read-only too (the rename does not need to write it) ...
  CHECK(base::SetPosixFilePermissions(shared, 0444));
  CHECK(crescent::SaveToUserPath(shared, "read-only", crescent::UserFileMode::kKeepExisting));
  CHECK(base::ReadFileToString(shared, &read) && read == "read-only");
  CHECK(base::GetPosixFilePermissions(shared, &mode));
  CHECK_EQ(mode & 0777, 0444);
  // ... and a secret (an export, the Recovery Kit) never keeps a wider mode.
  CHECK(base::SetPosixFilePermissions(shared, 0644));
  CHECK(crescent::SaveToUserPath(shared, "secret"));
  CHECK(base::GetPosixFilePermissions(shared, &mode));
  CHECK_EQ(mode & 0777, 0600);
  // A destination that is a symbolic link is replaced by the new file, not written through: what it pointed at is
  // untouched, and its permissions are not read (the new file is owner only, not 0644 like the target).
  const base::FilePath real = dir.GetPath().AppendASCII("real.png");
  const base::FilePath link = dir.GetPath().AppendASCII("link.png");
  CHECK(base::WriteFile(real, "original"));
  CHECK(base::SetPosixFilePermissions(real, 0644));
  CHECK(base::CreateSymbolicLink(real, link));
  CHECK(base::IsLink(link));
  CHECK(crescent::SaveToUserPath(link, "through the link?", crescent::UserFileMode::kKeepExisting));
  CHECK(!base::IsLink(link));
  CHECK(base::ReadFileToString(link, &read) && read == "through the link?");
  CHECK(base::GetPosixFilePermissions(link, &mode));
  CHECK_EQ(mode & 0777, 0600);
  CHECK(base::ReadFileToString(real, &read) && read == "original");
  CHECK(base::GetPosixFilePermissions(real, &mode));
  CHECK_EQ(mode & 0777, 0644);
  // A link that points nowhere is replaced the same way.
  const base::FilePath dangling = dir.GetPath().AppendASCII("dangling.png");
  CHECK(base::CreateSymbolicLink(dir.GetPath().AppendASCII("not-there"), dangling));
  CHECK(crescent::SaveToUserPath(dangling, "x", crescent::UserFileMode::kKeepExisting));
  CHECK(!base::IsLink(dangling) && !base::PathExists(dir.GetPath().AppendASCII("not-there")));
  umask(old_umask);
  // capture.png, draft.tmp, shared.png, real.png, link.png and dangling.png: no temporary file is left, and the
  // folder "blocked" is not a file.
  CHECK_EQ(count_files(), 6);
#endif
  std::cout << "USER_FILE_SAVE_PASS\n";
}

// The Downloads page's filter: no chip on in a row does not filter, chips of a row are "or", rows are "and"; the file types by type or extension.
void DownloadFilterPolicy() {
  using crescent::DownloadFileType;
  using crescent::DownloadFilter;
  using crescent::DownloadFilterKeeps;
  using crescent::IsDownloadOfType;
  DownloadFilter none;
  CHECK_EQ(none.count(), size_t(0));
  CHECK(DownloadFilterKeeps(none, "/p/one", "", "", false));  // every download stays
  CHECK(IsDownloadOfType(DownloadFileType::kImages, "image/png", "png"));
  CHECK(!IsDownloadOfType(DownloadFileType::kImages, "video/mp4", "mp4"));
  CHECK(IsDownloadOfType(DownloadFileType::kVideos, "video/mp4", "mp4"));
  CHECK(IsDownloadOfType(DownloadFileType::kAudio, "audio/mpeg", "mp3"));
  CHECK(!IsDownloadOfType(DownloadFileType::kAudio, "video/mp4", "mp4"));
  // The Documents the old menu had (text and PDF), and the usual office files.
  CHECK(IsDownloadOfType(DownloadFileType::kDocuments, "text/plain", "txt"));
  CHECK(IsDownloadOfType(DownloadFileType::kDocuments, "application/pdf", "pdf"));
  CHECK(IsDownloadOfType(DownloadFileType::kDocuments, "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "docx"));
  CHECK(IsDownloadOfType(DownloadFileType::kDocuments, "application/msword", "doc"));
  CHECK(IsDownloadOfType(DownloadFileType::kDocuments, "application/vnd.oasis.opendocument.text", "odt"));
  CHECK(!IsDownloadOfType(DownloadFileType::kDocuments, "application/zip", "zip"));
  // Archives: by type, or by extension for the ones with no well-known type (dmg, pkg, 7z, rar).
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "application/zip", "zip"));
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "application/gzip", "gz"));
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "", "dmg"));
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "", "pkg"));
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "", "7z"));
  CHECK(IsDownloadOfType(DownloadFileType::kArchives, "", "rar"));
  CHECK(!IsDownloadOfType(DownloadFileType::kArchives, "image/png", "png"));
  CHECK(!IsDownloadOfType(DownloadFileType::kArchives, "", ""));
  // A row with chips on keeps what matches any of them; the rows together keep what matches all.
  DownloadFilter filter;
  filter.types = {DownloadFileType::kImages, DownloadFileType::kVideos};
  CHECK_EQ(filter.count(), size_t(2));
  CHECK(DownloadFilterKeeps(filter, "/p/one", "image/png", "png", false));
  CHECK(DownloadFilterKeeps(filter, "/p/one", "video/mp4", "mp4", false));
  CHECK(!DownloadFilterKeeps(filter, "/p/one", "application/pdf", "pdf", false));
  filter.in_progress = true;
  CHECK_EQ(filter.count(), size_t(3));
  CHECK(!DownloadFilterKeeps(filter, "/p/one", "image/png", "png", false));
  CHECK(DownloadFilterKeeps(filter, "/p/one", "image/png", "png", true));
  filter.profiles = {"/p/two"};
  CHECK_EQ(filter.count(), size_t(4));
  CHECK(!DownloadFilterKeeps(filter, "/p/one", "image/png", "png", true));
  CHECK(DownloadFilterKeeps(filter, "/p/two", "image/png", "png", true));
  filter.profiles = {"/p/one", "/p/two"};
  CHECK(DownloadFilterKeeps(filter, "/p/one", "image/png", "png", true));
  CHECK(!DownloadFilterKeeps(filter, "/p/three", "image/png", "png", true));
}

void DownloadNames() {
  using crescent::DownloadDisplayName;
  // A right-to-left override makes "invoice‮fdp.exe" look like a PDF;
  // shown without it, the real extension is the one at the end.
  CHECK(DownloadDisplayName(u"invoice‮fdp.exe") == u"invoicefdp.exe");
  // Every bidi control: embeddings, overrides, isolates, marks.
  CHECK(DownloadDisplayName(u"a‪b‫c‬d‭e⁦f⁧g⁨h⁩i‎j‏k؜l") ==
        u"abcdefghijkl");
  // Invisible characters, separators and controls, also beyond the BMP (tags).
  CHECK(DownloadDisplayName(u"﻿re​port⁠.txt") == u"report.txt");
  CHECK(DownloadDisplayName(u"tab\there\nnew\u0085line\u007F.txt") == u"tabherenewline.txt");
  CHECK(DownloadDisplayName(u"soft­hy᠎phen x y￹z.txt") == u"softhyphenxyz.txt");
  CHECK(DownloadDisplayName(u"tag\U000E0041\U000E007Fged.txt") == u"tagged.txt");
  // Unpaired surrogates go too; emoji and joiners stay.
  CHECK(DownloadDisplayName(std::u16string(u"bad") + char16_t{0xD800} + u".txt") == u"bad.txt");
  CHECK(DownloadDisplayName(u"\U0001F600 notes.txt") == u"\U0001F600 notes.txt");
  CHECK(DownloadDisplayName(u"\U0001F468‍\U0001F469.txt") == u"\U0001F468‍\U0001F469.txt");
  CHECK(DownloadDisplayName(u"क्‍ष.txt") == u"क्‍ष.txt");
  CHECK(DownloadDisplayName(u"résumé (1).pdf") == u"résumé (1).pdf");
  CHECK(DownloadDisplayName(u"דוח.pdf") == u"דוח.pdf");
  CHECK(DownloadDisplayName(u"").empty());
  // A long name is shortened in the middle and keeps its end: padding can't
  // push ".dmg" out of view.
  using crescent::ElideDownloadName;
  CHECK(ElideDownloadName(u"short.pdf") == u"short.pdf");
  const std::u16string padded = u"invoice.pdf" + std::u16string(200, u'⠀') + u".dmg";
  const std::u16string elided = ElideDownloadName(padded);
  CHECK(elided.size() <= 80 && elided.ends_with(u".dmg") && elided.starts_with(u"invoice.pdf"));
  CHECK(elided.find(u'…') != std::u16string::npos);
  const std::u16string emoji_tail = std::u16string(100, u'a') + u"\U0001F600\U0001F600\U0001F600.txt";
  const std::u16string kept = ElideDownloadName(emoji_tail, 27);  // the cut lands inside an emoji
  CHECK(kept.ends_with(u".txt") && (kept[kept.find(u'…') + 1] & 0xFC00) != 0xDC00);
  // The declared type contradicts the file.
  using crescent::ContentTypeContradictsFile;
  CHECK(ContentTypeContradictsFile("application/pdf", ".dmg"));
  CHECK(ContentTypeContradictsFile("Image/PNG", "dmg"));
  CHECK(ContentTypeContradictsFile(" video/mp4 ; codecs=x", ".command"));
  CHECK(ContentTypeContradictsFile("audio/mpeg", ".jar") && ContentTypeContradictsFile("font/woff2", ".pkg"));
  CHECK(ContentTypeContradictsFile("text/plain", ".dmg") && ContentTypeContradictsFile("text/plain", ".jar"));
  CHECK(ContentTypeContradictsFile("image/png", ".sh"));  // a script is no image either
  // Scripts and property lists served as text are honest; unknown types
  // and octet streams claim nothing.
  for (const char* ext : {".sh", ".py", ".rb", ".pl", ".command", ".applescript", ".webloc", ".mobileconfig", "SH"}) {
    CHECK(!ContentTypeContradictsFile("text/plain; charset=utf-8", ext)) << ext;
  }
  CHECK(!ContentTypeContradictsFile("text/x-python", ".py") && !ContentTypeContradictsFile("text/xml", ".webloc"));
  for (const char* type : {"application/octet-stream", "application/x-apple-diskimage", "application/zip", "", "image/",
                           "application/pdfx", "text"}) {
    CHECK(!ContentTypeContradictsFile(type, ".dmg")) << type;
  }
  std::cout << "DOWNLOAD_NAMES_PASS\n";
}

void BulkArchive() {
  using crescent::BulkTabFacts;
  const BulkTabFacts today{}, pin{.pinned = true}, favorite{.pinned = true, .favorite = true}, pane{.split = true};
  CHECK(crescent::CanBulkArchiveTab(today) && !crescent::CanBulkArchiveTab(pin) && !crescent::CanBulkArchiveTab(favorite) &&
        !crescent::CanBulkArchiveTab(pane));
  CHECK_EQ(crescent::BulkArchivableCount({}), 0u);
  CHECK_EQ(crescent::BulkArchivableCount({today, today, today}), 3u);
  CHECK_EQ(crescent::BulkArchivableCount({today, pin, favorite, pane, today}), 2u);  // only the Today tabs
  CHECK_EQ(crescent::BulkArchivableCount({pin, favorite}), 0u);
  CHECK(crescent::BulkArchiveLabel(0) == u"Archive Tabs" && crescent::BulkArchiveLabel(1) == u"Archive 1 Tab" &&
        crescent::BulkArchiveLabel(5) == u"Archive 5 Tabs");
  // A grouped tab is archived like any other.
  CHECK(crescent::CanBulkArchiveTab({.grouped = true}));
  std::cout << "BULK_ARCHIVE_PASS\n";

  // Selecting in sidebar order, and selecting a folder.
  {
    using crescent::FolderSelectAction;
    // A range reads either way round, ends included.
    CHECK(crescent::SidebarRange(1, 3, 6) == (std::vector<size_t>{1, 2, 3}));
    CHECK(crescent::SidebarRange(3, 1, 6) == (std::vector<size_t>{1, 2, 3}));
    CHECK(crescent::SidebarRange(2, 2, 6) == (std::vector<size_t>{2}));
    CHECK(crescent::SidebarRange(0, 5, 6).size() == 6u);
    // A row that isn't in the list, or an empty list, gives nothing.
    CHECK(crescent::SidebarRange(0, 6, 6).empty());
    CHECK(crescent::SidebarRange(6, 0, 6).empty());
    CHECK(crescent::SidebarRange(0, 0, 0).empty());
    // A folder: some pins out of the selection selects them all; all in takes them out; none does nothing.
    CHECK(crescent::FolderSelection({}) == FolderSelectAction::kNone);
    CHECK(crescent::FolderSelection({false}) == FolderSelectAction::kSelect);
    CHECK(crescent::FolderSelection({true, false, true}) == FolderSelectAction::kSelect);
    CHECK(crescent::FolderSelection({true}) == FolderSelectAction::kDeselect);
    CHECK(crescent::FolderSelection({true, true, true}) == FolderSelectAction::kDeselect);
    std::cout << "BULK_ORDER_PASS\n";
  }

  // Moving a page within its split.
  {
    CHECK(!crescent::CanMoveInSplit(0, 1, true) && !crescent::CanMoveInSplit(0, 1, false));
    CHECK(crescent::CanMoveInSplit(0, 3, true) && !crescent::CanMoveInSplit(0, 3, false));
    CHECK(crescent::CanMoveInSplit(1, 3, true) && crescent::CanMoveInSplit(1, 3, false));
    CHECK(!crescent::CanMoveInSplit(2, 3, true) && crescent::CanMoveInSplit(2, 3, false));
    CHECK(!crescent::CanMoveInSplit(3, 3, false));  // not in the split
    CHECK(std::u16string(crescent::MoveInSplitLabel(false, false)) == u"Move Left in Split View");
    CHECK(std::u16string(crescent::MoveInSplitLabel(true, false)) == u"Move Right in Split View");
    CHECK(std::u16string(crescent::MoveInSplitLabel(false, true)) == u"Move Up in Split View");
    CHECK(std::u16string(crescent::MoveInSplitLabel(true, true)) == u"Move Down in Split View");
    // A right-to-left side-by-side split is mirrored; a stacked one is not.
    CHECK(std::u16string(crescent::MoveInSplitLabel(true, false, true)) == u"Move Left in Split View");
    CHECK(std::u16string(crescent::MoveInSplitLabel(false, false, true)) == u"Move Right in Split View");
    CHECK(std::u16string(crescent::MoveInSplitLabel(true, true, true)) == u"Move Down in Split View");
    std::cout << "SPLIT_MOVE_PASS\n";
  }

  // Saved widths of splits of three or four pages.
  {
    const std::vector<std::string> three = {"a1", "b2", "c3"};
    const std::string key = crescent::SplitWidthsKey(three);
    CHECK_EQ(key, "a1|b2|c3");
    // Two pages keep Chromium's own ratio; five can't be; an empty or too long identity can't be kept.
    CHECK(crescent::SplitWidthsKey({"a", "b"}).empty());
    CHECK(crescent::SplitWidthsKey({"a", "b", "c", "d", "e"}).empty());
    CHECK(crescent::SplitWidthsKey({"a", "", "c"}).empty());
    CHECK(crescent::SplitWidthsKey({"a", std::string(129, 'x'), "c"}).empty());
    CHECK(crescent::SplitWidthsKey({"a", "b|c", "d"}).empty());
    // Which shares can be kept.
    CHECK(crescent::IsValidSplitWidths({0.5, 0.3, 0.2}, 3));
    CHECK(crescent::IsValidSplitWidths({0.25, 0.25, 0.25, 0.25}, 4));
    CHECK(!crescent::IsValidSplitWidths({0.5, 0.5}, 2));
    CHECK(!crescent::IsValidSplitWidths({0.5, 0.3, 0.2}, 4));                // wrong count
    CHECK(!crescent::IsValidSplitWidths({0.9, 0.05, 0.05}, 3));              // narrower than a drag allows
    CHECK(!crescent::IsValidSplitWidths({0.5, 0.3, 0.3}, 3));                // not one
    CHECK(!crescent::IsValidSplitWidths({0.5, std::nan(""), 0.2}, 3));
    // Writing, reading back, and replacing the same split.
    base::DictValue store;
    CHECK(crescent::ReadSplitWidths(store, key, 3).empty());
    CHECK(crescent::WriteSplitWidths(store, key, {0.5, 0.3, 0.2}));
    auto got = crescent::ReadSplitWidths(store, key, 3);
    CHECK_EQ(got.size(), 3u);
    CHECK(std::abs(got[0] - 0.5) < 1e-9 && std::abs(got[2] - 0.2) < 1e-9);
    CHECK(crescent::ReadSplitWidths(store, key, 4).empty());                  // another count is another split
    CHECK(crescent::ReadSplitWidths(store, "a1|b2|d4", 3).empty());           // another page is another split
    CHECK(crescent::ReadSplitWidths(store, "b2|a1|c3", 3).empty());           // another order too
    CHECK(crescent::WriteSplitWidths(store, key, {0.4, 0.4, 0.2}));
    CHECK_EQ(store.FindList("entries")->size(), 1u);                          // replaced, not added
    CHECK(std::abs(crescent::ReadSplitWidths(store, key, 3)[0] - 0.4) < 1e-9);
    // Shares that can't be kept write nothing.
    CHECK(!crescent::WriteSplitWidths(store, key, {0.9, 0.05, 0.05}));
    CHECK(!crescent::WriteSplitWidths(store, "", {0.4, 0.4, 0.2}));
    CHECK(std::abs(crescent::ReadSplitWidths(store, key, 3)[0] - 0.4) < 1e-9);
    // Shares that sum a little off are normalized on reading.
    CHECK(crescent::WriteSplitWidths(store, "p|q|r", {0.334, 0.333, 0.334}));
    double total = 0;
    for (double share : crescent::ReadSplitWidths(store, "p|q|r", 3)) total += share;
    CHECK(std::abs(total - 1.0) < 1e-12);
    // The newest are kept.
    for (int i = 0; i < 70; ++i)
      CHECK(crescent::WriteSplitWidths(store, "k" + std::to_string(i) + "|x|y", {0.5, 0.3, 0.2}));
    CHECK_EQ(store.FindList("entries")->size(), crescent::kMaxSavedSplitWidths);
    CHECK(crescent::ReadSplitWidths(store, "k0|x|y", 3).empty());
    CHECK(!crescent::ReadSplitWidths(store, "k69|x|y", 3).empty());
    // A damaged store reads as nothing.
    base::DictValue damaged;
    damaged.Set("entries", base::ListValue().Append(base::DictValue().Set("key", key).Set("widths", "wide")));
    CHECK(crescent::ReadSplitWidths(damaged, key, 3).empty());
    std::cout << "SPLIT_WIDTHS_PASS\n";
  }
}

void SwitcherPreviews() {
  using crescent::FitPreview;
  using crescent::PreviewFit;
  // Wide, tall and exactly proportioned pictures all cover the 144 x 90 box on both sides.
  CHECK(FitPreview(1440, 900) == PreviewFit({144, 90}));
  CHECK(FitPreview(1000, 1000) == PreviewFit({144, 144}));   // a tall (here square) picture: width fills, the top shows
  CHECK(FitPreview(800, 200) == PreviewFit({360, 90}));      // a wide strip: height fills, the middle shows
  CHECK(FitPreview(72, 45) == PreviewFit({144, 90}));        // a small picture is scaled up to the box
  for (const auto [w, h] : {std::pair{1920, 1080}, std::pair{390, 844}, std::pair{3000, 100}, std::pair{1, 1}, std::pair{5, 3000}}) {
    const PreviewFit fit = FitPreview(w, h);
    CHECK(fit.width >= crescent::kSwitcherPreviewWidth && fit.height >= crescent::kSwitcherPreviewHeight) << w << "x" << h;
  }
  // No picture, or a bad box: nothing to draw.
  CHECK(FitPreview(0, 100) == PreviewFit() && FitPreview(100, 0) == PreviewFit() && FitPreview(-3, 5) == PreviewFit());
  CHECK(FitPreview(100, 100, 0, 90) == PreviewFit() && FitPreview(100, 100, 144, -1) == PreviewFit());
  // Live refresh: the page in front is copied as the picture box shows it (the top of a tall page, the middle of a wide one), at
  // up to twice the box's size (sharp on a 2x display), never enlarged.
  using crescent::SwitcherCapture;
  using crescent::SwitcherCaptureFor;
  CHECK(SwitcherCaptureFor(1300, 800) == SwitcherCapture({10, 0, 1280, 800, 288, 180}));        // wide: its middle
  CHECK(SwitcherCaptureFor(650, 690) == SwitcherCapture({0, 0, 650, 406, 288, 180}));           // tall: its top
  CHECK(SwitcherCaptureFor(400, 4000) == SwitcherCapture({0, 0, 400, 250, 288, 180}));          // a long page: still only the top
  CHECK(SwitcherCaptureFor(160, 100) == SwitcherCapture({0, 0, 160, 100, 160, 100}));            // exactly the box's shape, small: as it is
  CHECK(SwitcherCaptureFor(200, 100) == SwitcherCapture({20, 0, 160, 100, 160, 100}));           // small and wide
  CHECK(SwitcherCaptureFor(288, 180) == SwitcherCapture({0, 0, 288, 180, 288, 180}));
  CHECK(SwitcherCaptureFor(0, 100) == SwitcherCapture() && SwitcherCaptureFor(100, -5) == SwitcherCapture());
  for (const auto [w, h] : {std::pair{1920, 1080}, std::pair{390, 844}, std::pair{3000, 100}, std::pair{1, 1}, std::pair{5, 3000}, std::pair{2, 1}}) {
    const SwitcherCapture c = SwitcherCaptureFor(w, h);
    CHECK(c.width > 0 && c.height > 0 && c.x >= 0 && c.y >= 0 && c.x + c.width <= w && c.y + c.height <= h) << w << "x" << h;  // inside the view
    CHECK(c.out_width > 0 && c.out_height > 0 && c.out_width <= c.width && c.out_height <= c.height) << w << "x" << h;  // never enlarged
    CHECK(c.out_width <= 2 * crescent::kSwitcherPreviewWidth && c.out_height <= 2 * crescent::kSwitcherPreviewHeight) << w << "x" << h;
  }
  CHECK(crescent::kSwitcherRefreshPeriod >= base::Milliseconds(250) && crescent::kSwitcherRefreshPeriod <= base::Seconds(2));
  std::cout << "SWITCHER_PREVIEWS_PASS\n";
}

// A Space for each site (Quick Window "Open in").
void QuickWindowSiteSpaces() {
  using crescent::SiteSpace;
  CHECK_EQ(crescent::QuickWindowSiteKey("GitHub.com"), "github.com");
  CHECK_EQ(crescent::QuickWindowSiteKey("my-app_1.example.co.uk"), "my-app_1.example.co.uk");
  CHECK_EQ(crescent::QuickWindowSiteKey("[::1]:8080"), "[::1]:8080");
  CHECK(crescent::QuickWindowSiteKey("").empty());
  CHECK_EQ(crescent::QuickWindowSiteKey("Example.COM."), "example.com");  // a DNS name's trailing dot
  CHECK(crescent::QuickWindowSiteKey(".").empty());
  CHECK_EQ(crescent::QuickWindowSiteKey("a.."), "a.");  // only the one
  CHECK(crescent::QuickWindowSiteKey("a b").empty());           // not a host
  CHECK(crescent::QuickWindowSiteKey("a/b").empty());
  CHECK(crescent::QuickWindowSiteKey("bücher.example").empty());  // a punycode name is what a URL's host holds
  CHECK(crescent::QuickWindowSiteKey(std::string(254, 'a')).empty());
  CHECK(!crescent::QuickWindowSiteKey(std::string(253, 'a')).empty());

  // Remembering: newest first, one entry a site, capped.
  std::vector<SiteSpace> list;
  list = crescent::RememberSiteSpace(list, "a.com", "s1");
  list = crescent::RememberSiteSpace(list, "b.com", "s2");
  list = crescent::RememberSiteSpace(list, "A.com", "s3");  // the same site: moves up, new Space
  CHECK(list == (std::vector<SiteSpace>{{"a.com", "s3"}, {"b.com", "s2"}}));
  CHECK(crescent::RememberSiteSpace(list, "", "s1") == list);   // no site: nothing to remember
  CHECK(crescent::RememberSiteSpace(list, "x y", "s1") == list);
  CHECK(crescent::RememberSiteSpace(list, "c.com", "") == list);
  std::vector<SiteSpace> many;
  for (size_t i = 0; i < crescent::kQuickWindowSiteSpaceLimit + 5; ++i)
    many = crescent::RememberSiteSpace(many, "site" + std::to_string(i) + ".com", "s");
  CHECK_EQ(many.size(), crescent::kQuickWindowSiteSpaceLimit);
  CHECK_EQ(many.front().site, "site204.com");  // the newest stays
  CHECK_EQ(many.back().site, "site5.com");     // the oldest five went
  CHECK(crescent::ForgetSiteSpace(list, "A.COM") == (std::vector<SiteSpace>{{"b.com", "s2"}}));
  CHECK(crescent::ForgetSiteSpace(list, "none.com") == list);
  CHECK(crescent::ForgetSiteSpace(list, "") == list);
  CHECK(crescent::PruneSiteSpaces(list, {"s2"}) == (std::vector<SiteSpace>{{"b.com", "s2"}}));
  CHECK(crescent::PruneSiteSpaces(list, {}).empty());

  // The preference: written and read back, bad entries dropped.
  CHECK(crescent::ReadSiteSpaces(crescent::WriteSiteSpaces(list)) == list);
  base::ListValue dirty;
  dirty.Append(base::DictValue().Set("site", "ok.com").Set("space", "s1"));
  dirty.Append("not a dict");
  dirty.Append(base::DictValue().Set("site", "no-space.com"));
  dirty.Append(base::DictValue().Set("site", "Caps.com").Set("space", "s1"));       // not in key form
  dirty.Append(base::DictValue().Set("site", "bad host.com").Set("space", "s1"));
  dirty.Append(base::DictValue().Set("site", "ok.com").Set("space", "s9"));         // a repeat: the first wins
  dirty.Append(base::DictValue().Set("site", "empty.com").Set("space", ""));
  dirty.Append(base::DictValue().Set("site", 5).Set("space", "s1"));
  dirty.Append(base::DictValue().Set("site", "").Set("space", "s1"));               // no site: never matches a page
  dirty.Append(base::DictValue().Set("site", "dotted.com.").Set("space", "s1"));    // not in key form
  CHECK(crescent::ReadSiteSpaces(dirty) == (std::vector<SiteSpace>{{"ok.com", "s1"}}));
  base::ListValue huge;
  for (size_t i = 0; i < crescent::kQuickWindowSiteSpaceLimit + 20; ++i)
    huge.Append(base::DictValue().Set("site", "h" + std::to_string(i) + ".com").Set("space", "s1"));
  CHECK_EQ(crescent::ReadSiteSpaces(huge).size(), crescent::kQuickWindowSiteSpaceLimit);

  // Where "Open in" goes: the remembered Space while it exists, else here.
  const std::set<std::string> spaces = {"home", "work"};
  const std::vector<SiteSpace> memory = {{"github.com", "work"}, {"gone.com", "deleted"}};
  CHECK_EQ(crescent::RememberedQuickWindowSpace(true, memory, "github.com", spaces), "work");
  CHECK_EQ(crescent::RememberedQuickWindowSpace(true, memory, "GitHub.com", spaces), "work");
  CHECK(crescent::RememberedQuickWindowSpace(false, memory, "github.com", spaces).empty());  // setting off
  CHECK(crescent::RememberedQuickWindowSpace(true, memory, "gone.com", spaces).empty());     // Space deleted
  CHECK(crescent::RememberedQuickWindowSpace(true, memory, "other.com", spaces).empty());
  CHECK(crescent::RememberedQuickWindowSpace(true, memory, "", spaces).empty());  // no site
  CHECK_EQ(crescent::RememberedQuickWindowSpace(true, memory, "github.com", {"work"}), "work");
  CHECK(crescent::RememberedQuickWindowSpace(true, {}, "github.com", spaces).empty());
  CHECK(crescent::QuickWindowSpaceMatches(u"Design Work", crescent::QuickWindowSpaceQuery(u"  WORK ")));
  CHECK(crescent::QuickWindowSpaceMatches(u"Café", crescent::QuickWindowSpaceQuery(u"CAFÉ")));
  CHECK(crescent::QuickWindowSpaceMatches(u"Home", crescent::QuickWindowSpaceQuery(u" ")));
  CHECK(!crescent::QuickWindowSpaceMatches(u"Work", crescent::QuickWindowSpaceQuery(u"Home")));
  std::cout << "QUICK_WINDOW_SITE_SPACES_PASS\n";
}

void QuickWindowIdleAndHotkey() {
  using crescent::QuickWindowIdleExpired;
  // Never when off, whatever the time; expired only once the limit is reached.
  CHECK(!QuickWindowIdleExpired(0, base::Days(30)));
  CHECK(!QuickWindowIdleExpired(10, base::Minutes(9) + base::Seconds(59)));
  CHECK(QuickWindowIdleExpired(10, base::Minutes(10)) && QuickWindowIdleExpired(10, base::Hours(3)));
  CHECK(!QuickWindowIdleExpired(60, base::Minutes(59)) && QuickWindowIdleExpired(60, base::Hours(1)));
  CHECK(!QuickWindowIdleExpired(720, base::Hours(11)) && QuickWindowIdleExpired(720, base::Hours(12)));
  // A value that is not one of the choices never expires a window (a managed or edited preference).
  for (const int odd : {-5, 1, 11, 59, 100000}) CHECK(!QuickWindowIdleExpired(odd, base::Days(30)));
  CHECK(!QuickWindowIdleExpired(10, -base::Minutes(5)));
  CHECK(crescent::IsQuickWindowIdleChoice(0) && crescent::IsQuickWindowIdleChoice(720) && !crescent::IsQuickWindowIdleChoice(5));
  using crescent::QuickWindowHotkey;
  CHECK(crescent::QuickWindowHotkeyFromInt(0) == QuickWindowHotkey::kOff && crescent::QuickWindowHotkeyFromInt(1) == QuickWindowHotkey::kControlOptionSpace &&
        crescent::QuickWindowHotkeyFromInt(2) == QuickWindowHotkey::kControlOptionCommandSpace);
  for (const int odd : {-1, 3, 99}) CHECK(crescent::QuickWindowHotkeyFromInt(odd) == QuickWindowHotkey::kOff);
  CHECK(crescent::QuickWindowHotkeyLabel(QuickWindowHotkey::kOff) == u"Off" &&
        crescent::QuickWindowHotkeyLabel(QuickWindowHotkey::kControlOptionSpace) == (BUILDFLAG(IS_MAC) ? u"⌃⌥Space" : u"Ctrl+Alt+Space"));
  std::cout << "QUICK_WINDOW_IDLE_PASS\n";
}

void PeekSizeAndDim() {
  using crescent::PeekDim;
  using crescent::PeekMargins;
  using crescent::PeekSize;
  // Standard is what Peek has always been.
  CHECK(crescent::PeekCardMargins(PeekSize::kStandard, 1000, 800) == PeekMargins({32, 50}));
  CHECK(crescent::PeekCardMargins(PeekSize::kStandard, 300, 200) == PeekMargins({20, 24}));
  CHECK_EQ(crescent::PeekScrimAlpha(PeekDim::kStandard), 0x57);
  // Compact leaves more of the page, Large less, at every size of page.
  for (const auto [w, h] : {std::pair{1400, 900}, std::pair{900, 700}, std::pair{500, 400}, std::pair{320, 240}}) {
    const auto compact = crescent::PeekCardMargins(PeekSize::kCompact, w, h);
    const auto standard = crescent::PeekCardMargins(PeekSize::kStandard, w, h);
    const auto large = crescent::PeekCardMargins(PeekSize::kLarge, w, h);
    CHECK(compact.horizontal >= standard.horizontal && standard.horizontal >= large.horizontal) << w;
    CHECK(compact.vertical >= standard.vertical && standard.vertical >= large.vertical) << w;
    // The card always keeps a third of the area each way.
    for (const auto& m : {compact, standard, large}) {
      CHECK(m.horizontal * 2 <= w - w / 3 && m.vertical * 2 <= h - h / 3 + 1) << w << " " << h;
      CHECK(m.horizontal >= 0 && m.vertical >= 0);
    }
  }
  // A page too small for the usual band gets less.
  CHECK(crescent::PeekCardMargins(PeekSize::kCompact, 90, 60) == PeekMargins({20, 30}));
  CHECK(crescent::PeekCardMargins(PeekSize::kStandard, 0, 0) == PeekMargins({0, 0}));
  // Dim: none, light, standard, strong: increasing.
  CHECK_EQ(crescent::PeekScrimAlpha(PeekDim::kNone), 0);
  CHECK(crescent::PeekScrimAlpha(PeekDim::kLight) < crescent::PeekScrimAlpha(PeekDim::kStandard) &&
        crescent::PeekScrimAlpha(PeekDim::kStandard) < crescent::PeekScrimAlpha(PeekDim::kStrong));
  // Anything unknown is Standard.
  for (int value : {-1, 1, 3, 9}) CHECK(crescent::PeekSizeFromInt(value) == PeekSize::kStandard) << value;
  CHECK(crescent::PeekSizeFromInt(0) == PeekSize::kCompact && crescent::PeekSizeFromInt(2) == PeekSize::kLarge);
  CHECK(crescent::PeekDimFromInt(0) == PeekDim::kNone && crescent::PeekDimFromInt(1) == PeekDim::kLight &&
        crescent::PeekDimFromInt(3) == PeekDim::kStrong);
  CHECK(crescent::PeekDimFromInt(2) == PeekDim::kStandard && crescent::PeekDimFromInt(-5) == PeekDim::kStandard &&
        crescent::PeekDimFromInt(77) == PeekDim::kStandard);
  // Growing from the link: a chip at the click grows to the card.
  using crescent::PeekGrowOrigin;
  using crescent::PeekGrowRect;
  const gfx::Rect page(0, 0, 1000, 700);
  const gfx::Rect card(50, 28, 900, 644);
  const gfx::Rect chip = PeekGrowOrigin(gfx::Point(300, 200), page);
  CHECK(chip == gfx::Rect(272, 189, 56, 22));  // centred on the click
  CHECK(chip.Contains(gfx::Point(300, 200)));
  // Near an edge or a corner the chip stays inside the page.
  CHECK(PeekGrowOrigin(gfx::Point(2, 3), page) == gfx::Rect(0, 0, 56, 22));
  CHECK(PeekGrowOrigin(gfx::Point(999, 699), page) == gfx::Rect(944, 678, 56, 22));
  CHECK(page.Contains(PeekGrowOrigin(gfx::Point(500, 699), page)));
  // A click outside the page (the pointer elsewhere), or no page: no chip, so the card just appears.
  CHECK(PeekGrowOrigin(gfx::Point(-5, 10), page).IsEmpty() && PeekGrowOrigin(gfx::Point(1000, 10), page).IsEmpty());
  CHECK(PeekGrowOrigin(gfx::Point(10, 10), gfx::Rect()).IsEmpty());
  CHECK(PeekGrowRect(gfx::Rect(), card, 0.3) == card);  // no origin: the card in its place
  // From the chip (0) to the card (1), in between on the way, and never outside what's asked.
  CHECK(PeekGrowRect(chip, card, 0) == chip && PeekGrowRect(chip, card, 1) == card);
  CHECK(PeekGrowRect(chip, card, -3) == chip && PeekGrowRect(chip, card, 7) == card);  // clamped
  const gfx::Rect half = PeekGrowRect(chip, card, 0.5);
  CHECK(half == gfx::Rect(161, 108, 478, 333));
  gfx::Rect previous = chip;
  for (int i = 1; i <= 20; ++i) {  // grows steadily: each step is at least as large and reaches no further than the card
    const gfx::Rect now = PeekGrowRect(chip, card, i / 20.0);
    CHECK(now.width() >= previous.width() && now.height() >= previous.height()) << i;
    CHECK(now.x() <= previous.x() && now.y() <= previous.y() && now.right() >= previous.right() && now.bottom() >= previous.bottom()) << i;
    CHECK(card.Contains(now) || now.Contains(chip)) << i;
    previous = now;
  }
  // The darkening comes up with it.
  CHECK(crescent::PeekGrowScrimAlpha(0x57, 0) == 0 && crescent::PeekGrowScrimAlpha(0x57, 1) == 0x57);
  CHECK(crescent::PeekGrowScrimAlpha(0x57, 0.5) == 44 && crescent::PeekGrowScrimAlpha(0x80, 9) == 0x80 &&
        crescent::PeekGrowScrimAlpha(0x80, -1) == 0);
  CHECK(crescent::kPeekGrowDuration >= base::Milliseconds(120) && crescent::kPeekGrowDuration <= base::Milliseconds(400));
  std::cout << "PEEK_SIZE_DIM_PASS\n";
}

void SubtleScroll() {
  using namespace crescent;
  // A thin thumb inside a wider grab area: no track is drawn, only the thumb, faint at rest and firmer under the pointer.
  CHECK(kSubtleThumbWidth < kSubtleThumbWidthHovered);
  CHECK(kSubtleThumbWidthHovered + kSubtleThumbEdgeGap <= kSubtleScrollThickness);
  CHECK(kSubtleThumbWidthHovered <= 8 && kSubtleThumbMinLength >= 2 * kSubtleScrollThickness);
  CHECK(SubtleThumbWidth(SubtleThumbState::kIdle) == kSubtleThumbWidth);
  CHECK(SubtleThumbWidth(SubtleThumbState::kHovered) == SubtleThumbWidth(SubtleThumbState::kPressed));
  const int idle = SubtleThumbAlpha(SubtleThumbState::kIdle), hovered = SubtleThumbAlpha(SubtleThumbState::kHovered),
            pressed = SubtleThumbAlpha(SubtleThumbState::kPressed);
  CHECK(idle > 0 && idle <= 0x66);  // translucent: never an opaque grey bar
  CHECK(idle < hovered && hovered < pressed && pressed < 0xFF);
  std::cout << "SUBTLE_SCROLL_PASS\n";
}

void WindowPins() {
  using crescent::PinCopy;
  // Each pin once, in order; pins without an identity all kept.
  const std::vector<PinCopy> pins = {{"a", "s1", ""}, {"b", "s1", "x"}, {"c", "s1", "x"}, {"a", "s1", ""},
                                     {"d", "s2", ""}, {"", "s2", ""},   {"", "s2", ""},   {"e", "s1", "y"},
                                     {"f", "s1", "y"}, {"g", "s1", "y"}};
  const auto unique = crescent::UniquePins(pins);
  CHECK_EQ(unique.size(), 9u);
  CHECK(unique[0].identity == "a" && unique[3].identity == "d" && unique[4].identity.empty() && unique[5].identity.empty());
  // Runs of one Space keep the source's order.
  const auto runs = crescent::SpaceRuns(unique);
  CHECK_EQ(runs.size(), 3u);
  CHECK(runs[0] == std::make_pair(size_t{0}, size_t{3}) && runs[1] == std::make_pair(size_t{3}, size_t{6}) &&
        runs[2] == std::make_pair(size_t{6}, size_t{9}));
  CHECK(crescent::SpaceRuns({}).empty());
  // Split views to rebuild: two and three panes, in order.
  const auto splits = crescent::SplitPanes(unique);
  CHECK_EQ(splits.size(), 2u);
  CHECK(splits[0] == std::vector<std::string>({"b", "c"}) && splits[1] == std::vector<std::string>({"e", "f", "g"}));
  // A split with one copied pane, or a pane without an identity, isn't rebuilt.
  CHECK(crescent::SplitPanes({{"a", "s", "z"}}).empty());
  CHECK(crescent::SplitPanes({{"a", "s", "z"}, {"", "s", "z"}}).empty());
  // A deleted Space takes every pin in it (in a folder or not); a deleted folder takes its own and its subfolders'; nothing else.
  const std::vector<crescent::PinPlace> places = {{"a", "s1", ""}, {"b", "s1", "f1"}, {"c", "s1", "f2"}, {"d", "s2", "f3"}, {"e", "s2", ""}, {"", "s1", ""}};
  CHECK(crescent::PinsGoneWith(places, "s1", {}) == std::set<std::string>({"a", "b", "c"}));
  CHECK(crescent::PinsGoneWith(places, "s2", {}) == std::set<std::string>({"d", "e"}));
  CHECK(crescent::PinsGoneWith(places, "", {"f1", "f3"}) == std::set<std::string>({"b", "d"}));
  CHECK(crescent::PinsGoneWith(places, "", {"f2"}) == std::set<std::string>({"c"}));
  CHECK(crescent::PinsGoneWith(places, "", {}).empty());
  // Of those, the ones no window holds are what a deletion has to give to the Archive besides the tabs it closes.
  CHECK(crescent::TablessPinsGoneWith(places, {}, "s1", {}) == (std::vector<std::string>{"a", "b", "c"}));
  CHECK(crescent::TablessPinsGoneWith(places, {"b"}, "s1", {}) == (std::vector<std::string>{"a", "c"}));
  CHECK(crescent::TablessPinsGoneWith(places, {"a", "b", "c", "d", "e"}, "s1", {}).empty());
  CHECK(crescent::TablessPinsGoneWith(places, {"d"}, "", {"f1", "f3"}) == (std::vector<std::string>{"b"}));
  CHECK(crescent::TablessPinsGoneWith(places, {}, "", {}).empty());
  {
    // A pin kept twice is given once; a Favorite is no Space's.
    std::vector<crescent::PinPlace> twice = places;
    twice.push_back(places[0]);
    twice.push_back({"fav", "s1", "", true});
    CHECK(crescent::TablessPinsGoneWith(twice, {}, "s1", {}) == (std::vector<std::string>{"a", "b", "c"}));
  }
  CHECK(crescent::PinsGoneWith(places, "s9", {"f9"}).empty());
  CHECK(crescent::PinsGoneWith({}, "s1", {"f1"}).empty());
  // An empty folder id in the set is no folder: pins at the top of a Space are not in it.
  CHECK(crescent::PinsGoneWith(places, "", {""}).empty());
  // A Favorite shows a Space but is the Profile's: deleting the Space leaves it kept.
  const std::vector<crescent::PinPlace> with_favorite = {{"a", "s1", "", false}, {"fav", "s1", "", true}, {"b", "s1", "f1", false}};
  CHECK(crescent::PinsGoneWith(with_favorite, "s1", {}) == std::set<std::string>({"a", "b"}));
  CHECK(crescent::PinsGoneWith(with_favorite, "s1", {"f1"}) == std::set<std::string>({"a", "b"}));
  // A pin's title: its name alone while another window has its page open; else
  // kUnloaded for a single pin (the title carries no words for it: its button and its accessible description say it),
  // or "/" away from its saved page.
  using Mark = crescent::PinTitleMark;
  using crescent::PinTitleMarkFor;
  CHECK(PinTitleMarkFor(/*open_elsewhere=*/true, /*unloaded=*/true, /*split=*/false, /*away=*/true) == Mark::kNone);
  CHECK(PinTitleMarkFor(true, false, false, true) == Mark::kNone);
  CHECK(PinTitleMarkFor(true, true, true, false) == Mark::kNone);
  CHECK(PinTitleMarkFor(false, true, false, false) == Mark::kUnloaded);
  CHECK(PinTitleMarkFor(false, true, false, true) == Mark::kUnloaded);
  CHECK(PinTitleMarkFor(false, true, true, false) == Mark::kNone);
  CHECK(PinTitleMarkFor(false, true, true, true) == Mark::kAway);
  CHECK(PinTitleMarkFor(false, false, false, true) == Mark::kAway);
  CHECK(PinTitleMarkFor(false, false, false, false) == Mark::kNone);
  {
    // How a new window comes by the Profile's pins. One the person asked for, with no pins of its own, is filled and answers the request.
    using crescent::NewWindowFacts;
    using crescent::NewWindowFill;
    using crescent::PlanNewWindowFill;
    NewWindowFacts asked;
    asked.requested = true;
    auto plan = PlanNewWindowFill(asked);
    CHECK(plan.fill == NewWindowFill::kFill && plan.takes_request && plan.watch_copies);
    // ...not when it holds pins already, when nothing asked for it (a window of Chromium's own, an extension's), when it is a private window, a
    // restored one, or the Profile has no Spaces.
    auto with = [&](auto change) {
      NewWindowFacts facts = asked;
      change(facts);
      return PlanNewWindowFill(facts);
    };
    CHECK(with([](NewWindowFacts& f) { f.own_pins = true; }).fill == NewWindowFill::kNone);
    CHECK(with([](NewWindowFacts& f) { f.requested = false; }).fill == NewWindowFill::kNone);
    CHECK(with([](NewWindowFacts& f) { f.private_window = true; }).fill == NewWindowFill::kNone);
    CHECK(with([](NewWindowFacts& f) { f.restoring = true; }).fill == NewWindowFill::kNone);
    CHECK(with([](NewWindowFacts& f) { f.spaces = false; }).fill == NewWindowFill::kNone);
    // A window made by dragging a tab out needs no request. It waits while the drag goes on (a drag that ends in another window's tab strip closes
    // the new one, and a drag over a tab strip is not a window to fill), and then it is filled, whatever pins it holds (the dragged tab may be one).
    NewWindowFacts dragged;
    dragged.dragged_out = true;
    dragged.drag_active = true;
    plan = PlanNewWindowFill(dragged);
    CHECK(plan.fill == NewWindowFill::kWaitForDrag && !plan.takes_request && !plan.watch_copies);
    dragged.drag_active = false;
    plan = PlanNewWindowFill(dragged);
    CHECK(plan.fill == NewWindowFill::kFill);
    // It does not answer a request (the window that was asked for keeps its turn) and is never watched for being "only copies": it holds the
    // person's own page, so closing it is never right (HoldsOnlyPinCopies is false for a window with no watch).
    CHECK(!plan.takes_request && !plan.watch_copies);
    dragged.requested = true;
    plan = PlanNewWindowFill(dragged);
    CHECK(plan.fill == NewWindowFill::kFill && !plan.takes_request && !plan.watch_copies);
    // It holds pins of its own when the dragged tab is a pin: still filled, and the pin already there is not added again (FillAddsPin).
    dragged.own_pins = true;
    CHECK(PlanNewWindowFill(dragged).fill == NewWindowFill::kFill);
    CHECK(!crescent::FillAddsPin(/*window_holds_it=*/true, /*profile_dropped_it=*/false));
    CHECK(crescent::FillAddsPin(false, false));
    // A private window, a window with no Spaces, a restored one and a window with no tab left (its tabs went on into another window) get nothing,
    // while the drag goes on or after it.
    for (const bool active : {true, false}) {
      NewWindowFacts facts;
      facts.dragged_out = true;
      facts.drag_active = active;
      auto changed = [&](auto change) {
        NewWindowFacts other = facts;
        change(other);
        return PlanNewWindowFill(other);
      };
      CHECK(changed([](NewWindowFacts& f) { f.private_window = true; }).fill == NewWindowFill::kNone);
      CHECK(changed([](NewWindowFacts& f) { f.spaces = false; }).fill == NewWindowFill::kNone);
      // Chromium clones the source window's creation parameters (a restored window's: its creation source says session restore) and then sets the
      // drag's: a window torn off a restored window is still a drag's, and is filled (or waits for the drag) like any other.
      const auto cloned = changed([](NewWindowFacts& f) { f.restoring = true; });
      CHECK(cloned.fill == (active ? NewWindowFill::kWaitForDrag : NewWindowFill::kFill) && !cloned.takes_request && !cloned.watch_copies);
    }
    // A window that is only restored (no drag made it) still gets nothing, however long a request waits.
    CHECK(with([](NewWindowFacts& f) { f.restoring = true; f.requested = true; }).fill == NewWindowFill::kNone);
    NewWindowFacts empty;
    empty.dragged_out = true;
    empty.tabs_held = false;
    CHECK(PlanNewWindowFill(empty).fill == NewWindowFill::kNone);
    // A window brought back with its Today tabs, because the person asked for a window when there was none, carries a restore's marks and is
    // filled like the one they asked for, also when the menu command left no request. It takes a request that was left, and is never watched:
    // it holds their own pages. Pins it came back with (the whole session) are no bar: only the missing ones are added (FillAddsPin).
    NewWindowFacts reopened;
    reopened.reopening = true;
    reopened.restoring = true;
    plan = PlanNewWindowFill(reopened);
    CHECK(plan.fill == NewWindowFill::kFill && !plan.takes_request && !plan.watch_copies);
    reopened.requested = true;
    reopened.own_pins = true;
    plan = PlanNewWindowFill(reopened);
    CHECK(plan.fill == NewWindowFill::kFill && plan.takes_request && !plan.watch_copies);
    reopened.spaces = false;
    CHECK(PlanNewWindowFill(reopened).fill == NewWindowFill::kNone);
    reopened.spaces = true;
    reopened.private_window = true;
    CHECK(PlanNewWindowFill(reopened).fill == NewWindowFill::kNone);
    // Where a closing window's Today tabs go (the others, most recently used first): the first shown one, else one a Profile switch hid,
    // never one that is closing; with no window to take them they stay, and come back with the next window.
    using crescent::TodayTabsTarget;
    const crescent::TodayTargetFacts shown{false, false}, hidden{false, true}, closing{true, false}, closing_hidden{true, true};
    CHECK_EQ(TodayTabsTarget({}), -1);
    CHECK_EQ(TodayTabsTarget({shown, shown}), 0);
    CHECK_EQ(TodayTabsTarget({hidden, shown}), 1);
    CHECK_EQ(TodayTabsTarget({closing, hidden, hidden}), 1);
    CHECK_EQ(TodayTabsTarget({closing, closing_hidden}), -1);
    // A tab dragged into a window that exists makes no new window: nothing asks (no facts are ever planned for it).
    // Where the pins a window lacks go among those it holds (the template has A B C D E, in that order).
    using crescent::PinInsertionIndices;
    const std::vector<std::string> tpl = {"a", "b", "c", "d", "e"};
    // An empty window takes them all in order, one after the other (what a requested window always did).
    CHECK((PinInsertionIndices(tpl, {}, {"a", "b", "c", "d", "e"}) == std::vector<size_t>{0, 1, 2, 3, 4}));
    // C was torn off into this window and is held: the others go around it, before and after, in the template's order (not C, A, B, D, E).
    CHECK((PinInsertionIndices(tpl, {"c"}, {"a", "b", "d", "e"}) == std::vector<size_t>{0, 1, 3, 4}));
    // A pin torn off a window of the Profile with a different order (it holds X, not in the template) stays first; the pins follow it.
    CHECK((PinInsertionIndices(tpl, {"x"}, {"a", "b"}) == std::vector<size_t>{1, 2}));
    // Held B and D: A goes before B, C between them, E after D.
    CHECK((PinInsertionIndices(tpl, {"b", "d"}, {"a", "c", "e"}) == std::vector<size_t>{0, 2, 4}));
    // A split view of C and D (next to each other in the template) that the window holds as a split stays one unit: its panes are not added; the
    // pins around it land on both sides. One pane held: the other goes right after (or before) it.
    CHECK((PinInsertionIndices(tpl, {"c", "d"}, {"a", "b", "e"}) == std::vector<size_t>{0, 1, 4}));
    CHECK((PinInsertionIndices(tpl, {"c"}, {"d"}) == std::vector<size_t>{1}));
    CHECK((PinInsertionIndices(tpl, {"d"}, {"c"}) == std::vector<size_t>{0}));
    // A pin with no identity, or one the template does not have, goes last.
    CHECK((PinInsertionIndices(tpl, {"a", "b"}, {"", "q"}) == std::vector<size_t>{2, 3}));
    // `middle` is torn out of [left, middle, right] into a new window. The template window has lost it already ([left, right]); the snapshot the
    // Profile keeps has not ([left, middle, right]). The new window holds `middle`, and the fill must give [left, middle, right], not [middle, left, right].
    using crescent::MergePinOrders;
    {
      const std::vector<std::string> template_now = {"left", "right"};
      const std::vector<std::string> snapshot = {"left", "middle", "right"};
      const auto order = MergePinOrders(snapshot, template_now);
      CHECK((order == snapshot));
      std::vector<std::string> window = {"middle"};
      for (const std::string& id : {std::string("left"), std::string("right")}) {
        const size_t at = PinInsertionIndices(order, window, {id}).front();
        window.insert(window.begin() + static_cast<std::ptrdiff_t>(at), id);
      }
      CHECK((window == snapshot));
      // Without the snapshot (the template's order alone) it was the wrong one: the torn-off pin came first.
      std::vector<std::string> wrong = {"middle"};
      for (const std::string& id : {std::string("left"), std::string("right")}) {
        const size_t at = PinInsertionIndices(template_now, wrong, {id}).front();
        wrong.insert(wrong.begin() + static_cast<std::ptrdiff_t>(at), id);
      }
      CHECK((wrong == std::vector<std::string>{"middle", "left", "right"}));
      // A pin only the template has (made after the snapshot) goes after the pin before it; none before it: at the end.
      CHECK((MergePinOrders({"a", "b"}, {"a", "n", "b"}) == std::vector<std::string>{"a", "n", "b"}));
      CHECK((MergePinOrders({"a", "b"}, {"n", "a"}) == std::vector<std::string>{"a", "b", "n"}));
      CHECK((MergePinOrders({}, {"x", "y"}) == std::vector<std::string>{"x", "y"}));
    }
    // The snapshot is read again after the detach, from the source window that ordinary sync has put the pin back into at the END ([left, right,
    // middle]) and whose split view's panes it has put back loose: the order captured at the detach wins, and the split stays whole.
    using crescent::PinOrderForFill;
    using crescent::TearOffCopiesToRestore;
    {
      const std::vector<std::string> captured = {"left", "middle", "right"};
      const std::vector<std::string> wrong_snapshot = {"left", "right", "middle"};
      const std::vector<std::string> template_now = {"left", "right", "middle"};  // the source, after sync appended `middle` to it
      const auto order = PinOrderForFill(captured, wrong_snapshot, template_now);
      CHECK((order == captured));
      std::vector<std::string> window = {"middle"};
      for (const std::string& id : {std::string("left"), std::string("right")}) {
        const size_t at = PinInsertionIndices(order, window, {id}).front();
        window.insert(window.begin() + static_cast<std::ptrdiff_t>(at), id);
      }
      CHECK((window == captured));
      // Nothing captured: the snapshot (then the template's pins it lacks).
      CHECK((PinOrderForFill({}, wrong_snapshot, {"left", "new", "right"}) == std::vector<std::string>{"left", "new", "right", "middle"}));
      // The sync that gives the source its copy back inserts by the captured order too: the source holds [left, right], `middle` goes between.
      CHECK((PinInsertionIndices(captured, {"left", "right"}, {"middle"}) == std::vector<size_t>{1}));
      // A pinned split of two panes torn out of [a, s1, s2, b]: the source is repaired from the captured copies, whose split ids are kept, whatever
      // sync did (it has put both panes back as loose pins, or none): the panes come in order next to each other and are one split again.
      const std::vector<crescent::PinCopy> before = {{"a", "sp", ""}, {"s1", "sp", "x"}, {"s2", "sp", "x"}, {"b", "sp", ""}};
      const std::vector<std::string> before_order = {"a", "s1", "s2", "b"};
      const std::vector<std::string> moved = {"s1", "s2"};
      const auto back = TearOffCopiesToRestore(moved, {"a", "b"}, {"a", "s1", "s2", "b"}, {});
      CHECK((back == moved));
      std::vector<std::string> source = {"a", "b"};
      for (const std::string& id : back) {
        const size_t at = PinInsertionIndices(before_order, source, {id}).front();
        source.insert(source.begin() + static_cast<std::ptrdiff_t>(at), id);
      }
      CHECK((source == before_order));
      std::vector<crescent::PinCopy> moved_copies;
      for (const auto& copy : before)
        if (copy.identity == "s1" || copy.identity == "s2") moved_copies.push_back(copy);
      const auto panes = crescent::SplitPanes(crescent::UniquePins(moved_copies));
      CHECK(panes.size() == 1u && panes[0] == moved);
      // Sync has put both panes back loose already: nothing needs a copy, but the split is still repaired (the same panes are looked at).
      CHECK(TearOffCopiesToRestore(moved, {"a", "s1", "s2", "b"}, {"a", "s1", "s2", "b"}, {}).empty());
      CHECK(crescent::SplitPanes(crescent::UniquePins(moved_copies)).size() == 1u);
    }
    // One session per drag (DragSessionCapture). A multi-pin drag of B and D from [A, B, C, D] detaches them one after another: the order is taken at
    // the first and kept (it is not taken again from [A, C, D]), and both are among what moved. The window the drag made is then filled in [A, B, C, D].
    {
      using crescent::CaptureDetach;
      using crescent::ClaimDragSession;
      using crescent::DragSessionCapture;
      DragSessionCapture drag;
      CaptureDetach(drag, {"a", "b", "c", "d"}, {"b"});
      CaptureDetach(drag, {"a", "c", "d"}, {"d"});
      CHECK((drag.order == std::vector<std::string>{"a", "b", "c", "d"}) && (drag.moved == std::vector<std::string>{"b", "d"}));
      std::vector<std::string> window = {"b", "d"};
      for (const std::string& id : {std::string("a"), std::string("c")}) {
        window.insert(window.begin() + static_cast<std::ptrdiff_t>(PinInsertionIndices(drag.order, window, {id}).front()), id);
      }
      CHECK((window == std::vector<std::string>{"a", "b", "c", "d"}));
      // The source gets B and D back in their places: [A, C] becomes [A, B, C, D].
      std::vector<std::string> source = {"a", "c"};
      for (const std::string& id : drag.moved)
        source.insert(source.begin() + static_cast<std::ptrdiff_t>(PinInsertionIndices(drag.order, source, {id}).front()), id);
      CHECK((source == std::vector<std::string>{"a", "b", "c", "d"}));
      // The window the drag made claims it; no other window reads it.
      CHECK(ClaimDragSession(drag, 7));
      CHECK(ClaimDragSession(drag, 7));
      CHECK(!ClaimDragSession(drag, 8));
      // Later: a Today tab is torn off the same source after a pin was torn off and the pins were reordered. It is its own session, taken from the
      // order the source has then ([C, A, B] after the reorder), and nothing of the first session is in it: its window is filled in that order.
      DragSessionCapture later;
      CaptureDetach(later, {"c", "a", "b"}, {});
      CHECK((later.order == std::vector<std::string>{"c", "a", "b"}) && later.moved.empty() && !later.destination);
      CHECK(ClaimDragSession(later, 9));
      CHECK((PinOrderForFill(later.order, {}, {"c", "a", "b"}) == std::vector<std::string>{"c", "a", "b"}));
    }
    // A pin unpinned (anywhere) after the detach does not come back: what the Profile keeps is read when the repair runs (the snapshot, which an
    // unpin takes it out of, and every pin a window holds), not from what the session captured.
    {
      using crescent::PinsKeptNow;
      const std::vector<std::string> moved = {"b", "d"};
      // B was unpinned in the new window meanwhile: gone from the snapshot, not pinned anywhere. D is still pinned there.
      const auto kept = PinsKeptNow({"a", "c"}, {"a", "c", "d"}, {});
      CHECK(!kept.contains("b") && kept.contains("d"));
      CHECK((TearOffCopiesToRestore(moved, {"a", "c"}, kept, {}) == std::vector<std::string>{"d"}));
      // A pin a fill's ledger says the Profile dropped is not kept either, whatever a window still shows.
      CHECK(!PinsKeptNow({"a"}, {"a", "b"}, {"b"}).contains("b"));
    }
    // A drop on the footer's background does not reach a Today row nobody can see. With Today's rows ending inside the list's viewport the area runs
    // down to the footer (the empty space after the last row); with some hidden below the viewport it ends with the viewport.
    CHECK_EQ(crescent::TodayDropBottom(400, 560, /*rows_hidden_below=*/false), 560);
    CHECK_EQ(crescent::TodayDropBottom(400, 560, /*rows_hidden_below=*/true), 400);
    CHECK_EQ(crescent::TodayDropBottom(400, 380, false), 400);
    // The line a drag shows among Today's rows (the dragged rows left out): one place for every y, before the first row whose middle is below the
    // pointer, so a drop lands between any two rows of a long list and not only at its end.
    {
      using crescent::InsertionLineFor;
      using crescent::InsertionSlotAt;
      std::vector<gfx::Rect> today;
      for (int i = 0; i < 40; ++i) today.push_back(gfx::Rect(10, 100 + i * 32, 200, 28));  // a long list: 40 rows, 4 px apart
      CHECK_EQ(InsertionSlotAt(today, 0), 0u);                      // above the first row
      CHECK_EQ(InsertionSlotAt(today, 100 + 13), 0u);               // in the top half of the first row
      CHECK_EQ(InsertionSlotAt(today, 100 + 14), 1u);               // in its bottom half: before the second
      CHECK_EQ(InsertionSlotAt(today, 100 + 30), 1u);               // in the gap under it
      CHECK_EQ(InsertionSlotAt(today, 100 + 20 * 32 + 5), 20u);     // in the middle of a long list
      CHECK_EQ(InsertionSlotAt(today, 100 + 20 * 32 + 20), 21u);
      CHECK_EQ(InsertionSlotAt(today, 100 + 39 * 32 + 20), 40u);    // under the last row's middle: the end
      CHECK_EQ(InsertionSlotAt(today, 5000), 40u);
      // Every y has one slot, and the slots only grow as the pointer goes down.
      size_t last = 0;
      for (int y = 0; y < 1500; ++y) {
        const size_t slot = InsertionSlotAt(today, y);
        CHECK(slot >= last && slot <= today.size());
        last = slot;
      }
      // The line lies just above the row the drop goes before, or just under the last row, with that row's x and width.
      CHECK((InsertionLineFor(today, 0) == gfx::Rect(10, 95, 200, 8)));
      CHECK((InsertionLineFor(today, 20) == gfx::Rect(10, 100 + 20 * 32 - 5, 200, 8)));
      CHECK((InsertionLineFor(today, 40) == gfx::Rect(10, 100 + 39 * 32 + 28 - 3, 200, 8)));
      CHECK((InsertionLineFor({}, 0) == gfx::Rect()));
      // An empty Today shows its line at its top, where a first row's line would be, inset like the pinned list's end line.
      using crescent::EmptyTodayLine;
      CHECK((EmptyTodayLine(gfx::Rect(10, 100, 200, 0)) == gfx::Rect(18, 95, 184, 8)));
      CHECK((EmptyTodayLine(gfx::Rect(10, 100, 200, 300)) == EmptyTodayLine(gfx::Rect(10, 100, 200, 0))));
      CHECK((EmptyTodayLine(gfx::Rect(10, 100, 200, 0)).CenterPoint().y() == InsertionLineFor({gfx::Rect(10, 100, 200, 28)}, 0).CenterPoint().y()));
      CHECK((EmptyTodayLine(gfx::Rect(0, 50, 10, 0)).width() == 0));
      // Left out the rows being dragged, a gap of their size is between two rows: the drop goes before the row after it.
      std::vector<gfx::Rect> without = today;
      without.erase(without.begin() + 5);
      CHECK_EQ(InsertionSlotAt(without, 100 + 5 * 32 + 10), 5u);
    }
    // The rows are found in the order of their views, which is not the order they show in once a tab has been moved (its view stays at the end of the
    // container's children: a pin dragged out of a folder into Today landed 3 rows below its line, before the row whose view came first). They are put
    // top to bottom first. Today shows t1 t8 t3 [t7|t9: a split view, two tabs tall] p2 t0; its views are in the order t0 t1 t3 t7|t9 t8 p2.
    {
      using crescent::InsertionSlotAt;
      using crescent::RowOrderByTop;
      const std::vector<std::string> visual = {"t1", "t8", "t3", "t7|t9", "p2", "t0"};
      const std::vector<int> heights = {28, 28, 28, 60, 28, 28};
      std::map<std::string, gfx::Rect> placed;
      int y_top = 100;
      for (size_t i = 0; i < visual.size(); ++i) {
        placed[visual[i]] = gfx::Rect(10, y_top, 200, heights[i]);
        y_top += heights[i] + 4;
      }
      const std::vector<std::string> view_order = {"t0", "t1", "t3", "t7|t9", "t8", "p2"};
      std::vector<gfx::Rect> in_view_order;
      for (const std::string& name : view_order) in_view_order.push_back(placed.at(name));
      const int between_t3_and_split = placed.at("t3").bottom() + 2;
      // In the order of the views the first row whose middle is below the pointer is t0, which shows last: the drop went before it.
      CHECK(view_order[InsertionSlotAt(in_view_order, between_t3_and_split)] == "t0");
      std::vector<gfx::Rect> top_down_rects;
      std::vector<std::string> sorted_names;
      for (const size_t which : RowOrderByTop(in_view_order)) {
        top_down_rects.push_back(in_view_order[which]);
        sorted_names.push_back(view_order[which]);
      }
      CHECK((sorted_names == visual));
      CHECK(sorted_names[InsertionSlotAt(top_down_rects, between_t3_and_split)] == "t7|t9");
      CHECK(InsertionSlotAt(top_down_rects, placed.at("t0").bottom() + 10) == visual.size());  // under the last: the end
      CHECK(RowOrderByTop({}).empty());
      // Rows with one top keep the order they were found in.
      CHECK((RowOrderByTop({gfx::Rect(0, 5, 10, 10), gfx::Rect(0, 5, 10, 10), gfx::Rect(0, 0, 10, 10)}) == std::vector<size_t>{2, 0, 1}));
    }
    // Several rows dragged to one place keep their order: each goes before the same row (or one after another at the end), the first first; to the start
    // of a list each goes to the very front, so the last first.
    {
      using crescent::PlacementOrder;
      CHECK((PlacementOrder(3, /*first=*/false) == std::vector<size_t>{0, 1, 2}));
      CHECK((PlacementOrder(3, /*first=*/true) == std::vector<size_t>{2, 1, 0}));
      CHECK((PlacementOrder(1, true) == std::vector<size_t>{0}));
      CHECK(PlacementOrder(0, false).empty());
      // As the list takes them (MoveInOrder puts the item before `place.before`, or at the front): a, c taken out of a b c d to before d, and to the front.
      using crescent::MoveInOrder;
      using crescent::RowPlace;
      using crescent::SourceItem;
      const auto ids = [](const std::vector<SourceItem>& order) {
        std::string out;
        for (const SourceItem& item : order) out += item.id;
        return out;
      };
      const std::vector<SourceItem> list = {{"a", false}, {"b", false}, {"c", false}, {"d", false}};
      std::vector<SourceItem> now = list;
      const std::vector<SourceItem> taken = {{"a", false}, {"c", false}};
      for (const size_t at : PlacementOrder(taken.size(), false)) now = MoveInOrder(now, taken[at], RowPlace{"", "d", false});
      CHECK(ids(now) == "bacd");
      now = list;
      for (const size_t at : PlacementOrder(taken.size(), true)) now = MoveInOrder(now, taken[at], RowPlace{"", "", true});
      CHECK(ids(now) == "acbd");
      now = list;
      for (const size_t at : PlacementOrder(taken.size(), false)) now = MoveInOrder(now, taken[at], RowPlace{"", "", false});
      CHECK(ids(now) == "bdac");
    }
    // A split torn out from between folders and loose pins: the Space shows Welcome, Research, [Left|Right], p1, p2. The folders are placed before the split's
    // first pane. While the row is dragged the folders leave it (anchored to the pin after it, p1: slot 0); when the pins come back at the head of the
    // window they would then show ABOVE the folders. A drag that took the pins to another window leaves the folders as they were.
    {
      using crescent::OrderOutlineList;
      using crescent::OutlinePlacement;
      using crescent::PinRowFolders;
      using crescent::PinRowFoldersAfterDrag;
      const std::vector<std::string> rows = {"left", "p1", "p2"};  // the split is one row, its first pane standing for it
      const std::vector<OutlinePlacement> before = {{std::string("left"), 0}, {std::string("left"), 0}};  // Welcome, Research
      const std::vector<OutlinePlacement> after_leaving = {{std::string("p1"), 0}, {std::string("p1"), 0}};
      const auto show = [&](const std::vector<OutlinePlacement>& placed) {
        std::string out;
        for (const auto& item : OrderOutlineList(rows, placed, /*unplaced_first=*/true))
          out += (item.folder ? (item.index == 0 ? "W " : "R ") : (rows[item.index] + " "));
        return out;
      };
      CHECK_EQ(show(before), std::string("W R left p1 p2 "));
      // The folders left it for good, as a drop in this window does: the returned split sits above them.
      CHECK_EQ(show(after_leaving), std::string("left W R p1 p2 "));
      // A tear-off (the pins are not in the window any more) puts the folders back; so does a drop into another window's strip.
      CHECK(PinRowFoldersAfterDrag(/*all_here=*/false, /*moved_away=*/true, false, false) == PinRowFolders::kPutBack);
      CHECK(PinRowFoldersAfterDrag(false, false, false, true) == PinRowFolders::kPutBack);
      // In this window: dropped elsewhere, or in a new order, they leave for good; called off in the first order they go back; a click does nothing.
      CHECK(PinRowFoldersAfterDrag(true, true, false, false) == PinRowFolders::kKeepLeft);
      CHECK(PinRowFoldersAfterDrag(true, false, false, false) == PinRowFolders::kKeepLeft);
      CHECK(PinRowFoldersAfterDrag(true, false, true, true) == PinRowFolders::kPutBack);
      CHECK(PinRowFoldersAfterDrag(true, false, true, false) == PinRowFolders::kNothing);
      // The returning split goes back at the head of the strip, the folders before its first pane again: Welcome, Research, the split, p1, p2.
      CHECK_EQ(show(before), std::string("W R left p1 p2 "));
      // And a split torn out from the middle of loose pins keeps its place among them (no folder anchored there): p1, [Left|Right], p2.
      const std::vector<std::string> mid = {"p1", "left", "p2"};
      std::string order;
      for (const auto& item : OrderOutlineList(mid, before, true)) order += (item.folder ? "F " : mid[item.index] + " ");
      CHECK_EQ(order, std::string("p1 F F left p2 "));
    }
    // Windows A and B hold X; X is torn off A into a third window C. A lacks X, the Profile keeps it: A is given its copy back. It is not when A
    // holds it, the Profile no longer keeps it, or dropped it meanwhile; each once, in the order the pins had.
    using crescent::TearOffCopiesToRestore;
    CHECK((TearOffCopiesToRestore({"x"}, {"y"}, {"x", "y"}, {}) == std::vector<std::string>{"x"}));
    CHECK(TearOffCopiesToRestore({"x"}, {"x", "y"}, {"x", "y"}, {}).empty());
    CHECK(TearOffCopiesToRestore({"x"}, {"y"}, {"y"}, {}).empty());
    CHECK(TearOffCopiesToRestore({"x"}, {"y"}, {"x", "y"}, {"x"}).empty());
    // A pinned split torn off: both panes come back, in their order.
    CHECK((TearOffCopiesToRestore({"c", "d", "c", ""}, {"a"}, {"a", "c", "d"}, {}) == std::vector<std::string>{"c", "d"}));
    // The window the pins came back to takes them where they were: A B (C D torn off) E becomes A B C D E.
    {
      std::vector<std::string> now = {"a", "b", "e"};
      std::vector<size_t> where;
      for (const std::string& id : TearOffCopiesToRestore({"c", "d"}, {"a", "b", "e"}, {"a", "b", "c", "d", "e"}, {})) {
        const size_t at = PinInsertionIndices(tpl, now, {id}).front();
        now.insert(now.begin() + static_cast<std::ptrdiff_t>(at), id);
        where.push_back(at);
      }
      CHECK((now == std::vector<std::string>{"a", "b", "c", "d", "e"}) && (where == std::vector<size_t>{2, 3}));
    }
    // The wait: asked again every 200 ms for at most 15 minutes.
    CHECK_EQ(crescent::kDragFillPollMs * crescent::kDragFillMaxPolls, 900000);
  }
  std::cout << "WINDOW_PINS_POLICY_PASS\n";
}

void WindowPinsSync() {
  using crescent::HeldPin;
  using crescent::PinFacts;
  using crescent::PinSyncAction;
  using crescent::PinSyncStep;
  using crescent::WindowHolds;
  PinFacts pin;
  pin.identity = "p";
  pin.space = "s1";
  pin.folder = "f1";
  pin.name = "Mail";
  pin.emoji = "M";
  pin.saved_url = "https://example.test/";
  pin.pinned = true;
  const auto held = [&](bool unloaded) { return HeldPin{pin, unloaded}; };
  const auto windows = [](std::vector<WindowHolds> list) { return list; };

  // Windows in step get nothing; that is what stops windows telling each other.
  CHECK(crescent::PlanPinSync(pin, windows({{{held(true)}, true}, {{held(false)}, true}})).empty());
  CHECK(crescent::PlanPinSync(pin, {}).empty());
  // A pin without an identity can't be matched.
  PinFacts anonymous = pin;
  anonymous.identity.clear();
  CHECK(crescent::PlanPinSync(anonymous, windows({{{}, true}})).empty());

  // A pin made in one window is added where there's no copy.
  auto steps = crescent::PlanPinSync(pin, windows({{{}, true}, {{held(true)}, true}, {{}, false}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kAdd}, {2, 0, PinSyncAction::kAdd}}));

  // Rename, emoji, folder, Space, Favorite and the saved page each bring a copy in step, loaded or not.
  for (int field = 0; field < 6; ++field) {
    PinFacts changed = pin;
    if (field == 0) changed.name = "Inbox";
    if (field == 1) changed.emoji = "I";
    if (field == 2) changed.folder = "f2";
    if (field == 3) changed.space = "s2";
    if (field == 4) changed.favorite = true;
    if (field == 5) changed.saved_url = "https://example.test/inbox";
    for (bool unloaded : {true, false}) {
      steps = crescent::PlanPinSync(changed, windows({{{HeldPin{pin, unloaded}}, true}}));
      CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kUpdate}})) << field;
    }
  }

  // Two copies in one window: the loaded one is kept (and updated), the placeholder goes.
  PinFacts renamed = pin;
  renamed.name = "Inbox";
  steps = crescent::PlanPinSync(renamed, windows({{{held(true), held(false)}, true}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 1, PinSyncAction::kUpdate}, {0, 0, PinSyncAction::kClose}}));
  // Two placeholders: the first is kept.
  steps = crescent::PlanPinSync(pin, windows({{{held(true), held(true)}, false}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 1, PinSyncAction::kClose}}));

  // A pin removed: a placeholder is closed, an open page stays as an ordinary tab.
  PinFacts gone = pin;
  gone.pinned = false;
  steps = crescent::PlanPinSync(gone, windows({{{held(true)}, true}, {{held(false)}, true}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kClose}, {1, 0, PinSyncAction::kUnpin}}));
  // ... but never a window's last tab: it stays, as an ordinary tab.
  steps = crescent::PlanPinSync(gone, windows({{{held(true)}, false}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kUnpin}}));
  // With a loaded copy beside it a placeholder can close: the window keeps a tab.
  steps = crescent::PlanPinSync(gone, windows({{{held(true), held(false)}, false}}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kClose}, {0, 1, PinSyncAction::kUnpin}}));
  // Windows without a copy are left alone.
  CHECK(crescent::PlanPinSync(gone, windows({{{}, true}})).empty());

  // Another computer unpinned the pin (kUnpin, #334 round 11): which copy the person's own Unpin is applied to, and, owner decision 2026-12-10 ("Only where it's open"), when the pin just goes away here.
  {
    using crescent::PlanRemoteUnpin;
    using crescent::RemoteUnpinCopy;
    using crescent::RemoteUnpinPlan;
    using Kind = RemoteUnpinPlan::Kind;
    // {pinned, loaded, space_shown, active}
    // One copy: it is the one.
    RemoteUnpinPlan plan = PlanRemoteUnpin({{true, true, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    // A copy in each of three windows alike: the first (the window used most recently).
    plan = PlanRemoteUnpin({{true, true, false, false}, {true, true, false, false}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    // A loaded page before a placeholder (even in the window that shows the Space and is in front: the placeholders elsewhere close, one Today tab is left).
    plan = PlanRemoteUnpin({{true, false, true, true}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    // Of loaded pages, a window that shows the pin's Space before one that does not, and the page in front before the others.
    plan = PlanRemoteUnpin({{true, true, false, true}, {true, true, true, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    plan = PlanRemoteUnpin({{true, true, true, false}, {true, true, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    plan = PlanRemoteUnpin({{true, true, false, false}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    // A pin that is loaded before a tab that is an ordinary page under the pin's identity already (a pin has to leave Pinned first): the page alone is only given an identity of its own later.
    plan = PlanRemoteUnpin({{false, true, true, true}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    plan = PlanRemoteUnpin({{false, true, true, true}, {true, false, true, true}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 2);
    // An ordinary page that is loaded and nothing but placeholders pinned (#334 round 12: the person unpinned the loaded copy here a moment before the other computer's unpin came, and another window
    // still holds its placeholder): the page is the one, not the placeholder, which would be given a second Today tab.
    plan = PlanRemoteUnpin({{false, true, false, false}, {true, false, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    plan = PlanRemoteUnpin({{true, false, true, true}, {false, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    // Of two loaded pages the window that shows the Space, then the one in front, as before; and an ordinary tab that is unloaded is still the person's page (round 15: never closed, and the pinned placeholder beside it is not chosen).
    plan = PlanRemoteUnpin({{false, true, false, false}, {false, true, true, false}, {true, false, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    plan = PlanRemoteUnpin({{false, false, true, true}, {true, false, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    plan = PlanRemoteUnpin({{false, true, true, true}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 0);
    // Placeholders only (#334 round 15, owner decision 2026-12-10): a computer that has not got the pin's page loses the pin; every placeholder closes and no tab opens.
    plan = PlanRemoteUnpin({{true, false, true, true}});
    CHECK(plan.kind == Kind::kClosePlaceholders);
    plan = PlanRemoteUnpin({{true, false, false, false}, {true, false, true, true}, {true, false, false, true}});
    CHECK(plan.kind == Kind::kClosePlaceholders);
    // One loaded copy anywhere keeps it (the placeholders of other windows then close with the pass), whichever window it is in and whatever is in front.
    plan = PlanRemoteUnpin({{true, false, true, true}, {true, false, true, false}, {true, true, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 2);
    // An ordinary tab under the pin's identity is the person's own page, loaded or not: it is never closed here, and it is the one kept.
    plan = PlanRemoteUnpin({{true, false, true, true}, {false, false, false, false}});
    CHECK(plan.kind == Kind::kUnpinCopy && plan.copy == 1);
    // No copy anywhere: nothing to do (the pin is forgotten and acknowledged; no tab is opened from a saved address any more).
    CHECK(PlanRemoteUnpin({}).kind == Kind::kNothing);
  }
  // A fill planned earlier (the second batch of more than 25 pins) asks the Profile's present truth before it adds a pin (#334 rounds 11 and 12).
  {
    using crescent::FillLedger;
    FillLedger ledger;
    // Nothing is remembered for a pin no fill names (ordinary browsing drops and keeps ids all the time): the ledger stays empty.
    crescent::LedgerDropsPin(ledger, "a");
    crescent::LedgerKeepsPin(ledger, "b");
    CHECK(ledger.empty() && !crescent::LedgerHasDropped(ledger, "a"));
    // A fill names two pins; the Profile drops one.
    crescent::FillNamesPin(ledger, "a");
    crescent::FillNamesPin(ledger, "b");
    CHECK(!crescent::LedgerHasDropped(ledger, "a"));
    crescent::LedgerDropsPin(ledger, "a");
    crescent::LedgerDropsPin(ledger, "a");  // (again: still one)
    CHECK(crescent::LedgerHasDropped(ledger, "a") && !crescent::LedgerHasDropped(ledger, "b") && !crescent::LedgerHasDropped(ledger, "unnamed"));
    // Reported as a pin again: it is the Profile's.
    crescent::LedgerKeepsPin(ledger, "a");
    CHECK(!crescent::LedgerHasDropped(ledger, "a"));
    crescent::LedgerDropsPin(ledger, "a");
    // A second fill names the dropped pin (a window opened before the queued unpin pass ran took a placeholder of it as its template): the mark stays for the new fill and the first one (round 13).
    crescent::FillNamesPin(ledger, "a");
    CHECK(crescent::LedgerHasDropped(ledger, "a") && ledger.at("a").fills == 2);
    // Only the Profile's report of it as a pin again clears the mark, for both fills.
    crescent::LedgerKeepsPin(ledger, "a");
    CHECK(!crescent::LedgerHasDropped(ledger, "a") && ledger.at("a").fills == 2);
    crescent::LedgerDropsPin(ledger, "a");
    CHECK(crescent::FillAddsPin(false, crescent::LedgerHasDropped(ledger, "a")) == false);
    // The fills that named a pin are over: its entry goes with the last one, and nothing is left behind.
    crescent::FillReleasesPin(ledger, "a");
    CHECK(ledger.contains("a") && ledger.at("a").fills == 1);
    crescent::LedgerDropsPin(ledger, "a");
    crescent::FillReleasesPin(ledger, "a");
    CHECK(!ledger.contains("a") && !crescent::LedgerHasDropped(ledger, "a") && ledger.contains("b"));
    crescent::FillReleasesPin(ledger, "never-named");  // (a release without a name changes nothing)
    crescent::FillReleasesPin(ledger, "b");
    CHECK(ledger.empty());
    // A long session: many pins dropped and kept with no fill outstanding, or with fills that have finished, leaves nothing.
    for (int i = 0; i < 100; ++i) {
      const std::string id = "pin" + std::to_string(i);
      crescent::LedgerDropsPin(ledger, id);
      crescent::FillNamesPin(ledger, id);
      crescent::LedgerDropsPin(ledger, id);
      crescent::FillReleasesPin(ledger, id);
      crescent::LedgerDropsPin(ledger, id);
    }
    CHECK(ledger.empty());
    CHECK(crescent::FillAddsPin(false, false));
    CHECK(!crescent::FillAddsPin(true, false));   // the window has it
    CHECK(!crescent::FillAddsPin(false, true));   // the Profile dropped it
    CHECK(!crescent::FillAddsPin(true, true));
  }
  // A report still waiting for the pass when another computer unpins the pin (#334 round 12): an edit made just before its window closed would make the pin the Profile's again.
  {
    using crescent::QueuedReportDiesWithRemoteUnpin;
    //                                        {for the pin, says pinned, only rows}
    CHECK(QueuedReportDiesWithRemoteUnpin(true, true, false));    // a rename, whether its page is gone (its window closed) or alive in a popup (round 13): any earlier report that says pinned
    CHECK(!QueuedReportDiesWithRemoteUnpin(true, false, false));  // the report of an unpin: it stays
    CHECK(!QueuedReportDiesWithRemoteUnpin(true, true, true));    // a load only refreshes rows
    CHECK(!QueuedReportDiesWithRemoteUnpin(false, true, false));  // another pin's, or another Profile's
  }

  // The window holding the changed tab: it is the copy the others agree with.
  WindowHolds mine;
  mine.holds_source = true;
  CHECK(crescent::PlanPinSync(pin, windows({mine})).empty());  // never added a copy of itself
  mine.held = {held(true), held(false)};
  // A tab dragged in beside its own placeholder: the placeholder goes, a loaded second copy stays.
  steps = crescent::PlanPinSync(pin, windows({mine}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kClose}}));
  // Never updated either, whatever the other copy says.
  PinFacts moved = pin;
  moved.folder = "f9";
  CHECK(crescent::PlanPinSync(moved, windows({mine})) == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kClose}}));
  // A pin removed from the window that holds the source: its other copies go, as in any window.
  steps = crescent::PlanPinSync(gone, windows({mine}));
  CHECK(steps == std::vector<PinSyncStep>({{0, 0, PinSyncAction::kClose}, {0, 1, PinSyncAction::kUnpin}}));

  // Which report decides: an edit or a removal beats a pin put into a window with a copy open, which beats a load.
  using crescent::PinChangeKind;
  using crescent::PinChangeRank;
  using crescent::PinReportReplaces;
  CHECK_EQ(PinChangeRank(PinChangeKind::kEdit, true), 3);
  CHECK_EQ(PinChangeRank(PinChangeKind::kPin, false), 3);
  CHECK_EQ(PinChangeRank(PinChangeKind::kPin, true), 2);
  CHECK_EQ(PinChangeRank(PinChangeKind::kLoad, true), 1);
  // An old copy turning up (a restored window, a drag) after an edit must not undo it ...
  CHECK(!PinReportReplaces(PinChangeKind::kEdit, true, PinChangeKind::kPin, true));
  CHECK(!PinReportReplaces(PinChangeKind::kEdit, true, PinChangeKind::kLoad, true));
  CHECK(!PinReportReplaces(PinChangeKind::kPin, false, PinChangeKind::kPin, true));
  // ... but a later edit, or a later removal, replaces an earlier one, and a copy beats a load.
  CHECK(PinReportReplaces(PinChangeKind::kEdit, true, PinChangeKind::kEdit, true));
  CHECK(PinReportReplaces(PinChangeKind::kEdit, true, PinChangeKind::kPin, false));
  CHECK(PinReportReplaces(PinChangeKind::kLoad, true, PinChangeKind::kPin, true));
  CHECK(PinReportReplaces(PinChangeKind::kLoad, true, PinChangeKind::kLoad, true));
  CHECK(!PinReportReplaces(PinChangeKind::kPin, true, PinChangeKind::kLoad, true));

  // The window a new one copies: the first with the most pins, none when nobody has any.
  CHECK_EQ(crescent::TemplateWindow({}), -1);
  CHECK_EQ(crescent::TemplateWindow({0, 0}), -1);
  CHECK_EQ(crescent::TemplateWindow({2, 5, 5, 1}), 1);
  CHECK_EQ(crescent::TemplateWindow({0, 3}), 1);
  // A pin the person made from a tab that was already there is their word: it
  // never takes a stale copy's data (a reopened window's), and a later report of
  // a copy catching up does not replace it.
  {
    using crescent::PinChangeKind;
    using crescent::PinCopyCatchesUp;
    CHECK(PinCopyCatchesUp(PinChangeKind::kPin, true, true));
    CHECK(!PinCopyCatchesUp(PinChangeKind::kPinnedHere, true, true));
    CHECK(!PinCopyCatchesUp(PinChangeKind::kPin, true, false));
    CHECK(!PinCopyCatchesUp(PinChangeKind::kPin, false, true));
    CHECK(!PinCopyCatchesUp(PinChangeKind::kEdit, true, true));
    CHECK(PinReportReplaces(PinChangeKind::kPin, true, PinChangeKind::kPinnedHere, true));
    CHECK(!PinReportReplaces(PinChangeKind::kPinnedHere, true, PinChangeKind::kPin, true));
    CHECK(!PinReportReplaces(PinChangeKind::kPinnedHere, true, PinChangeKind::kLoad, true));
    CHECK(PinReportReplaces(PinChangeKind::kPinnedHere, true, PinChangeKind::kPin, false));
    CHECK(PinReportReplaces(PinChangeKind::kPinnedHere, true, PinChangeKind::kEdit, true));
  }
  {
    // Review 2: a cancelled close leaves nothing behind; the newest attempt's own pin and reason count, in both orders.
    using crescent::removals::Why;
    crescent::PinClosingState a;
    a.Begin("pin-1", Why::kApplied);
    a.Cancel();
    CHECK(!a.Gone());
    a.Begin("pin-2", Why::kPersonDeleted);  // the person's attempt after another computer's was cancelled
    CHECK(a.Gone() && a.Gone()->first == "pin-2" && a.Gone()->second == Why::kPersonDeleted);
    crescent::PinClosingState b;
    b.Begin("pin-1", Why::kPersonDeleted);
    b.Cancel();
    b.Begin("pin-1", Why::kApplied);  // another computer's attempt after the person's was cancelled
    CHECK(b.Gone() && b.Gone()->second == Why::kApplied && !crescent::removals::WritesMarker(b.Gone()->second));
  }
  std::cout << "WINDOW_PINS_SYNC_PASS\n";
  // A split view's row (crescent/split_row.h).
  {
    using crescent::SplitRowButton;
    using crescent::SplitRowButtonFor;
    // Pinned: "−" while open, shown or not; "×" once closed; nothing while only
    // another window has it open.
    CHECK(SplitRowButtonFor({.pinned = true, .shown = true, .open = true}) == SplitRowButton::kClose);
    CHECK(SplitRowButtonFor({.pinned = true, .open = true}) == SplitRowButton::kClose);
    CHECK(SplitRowButtonFor({.pinned = true, .open = true, .open_elsewhere = true}) == SplitRowButton::kClose);
    CHECK(SplitRowButtonFor({.pinned = true}) == SplitRowButton::kArchive);
    CHECK(SplitRowButtonFor({.pinned = true, .open_elsewhere = true}) == SplitRowButton::kNone);
    // Today: one "×" for the whole row unless the window shows it, when each
    // page has its own.
    CHECK(SplitRowButtonFor({}) == SplitRowButton::kArchive);
    CHECK(SplitRowButtonFor({.shown = true}) == SplitRowButton::kNone);
    CHECK(crescent::SplitPageShowsClose(false, true));
    CHECK(!crescent::SplitPageShowsClose(false, false));
    CHECK(!crescent::SplitPageShowsClose(true, true));
    CHECK(!crescent::SplitPageShowsClose(true, false));
    // Drawn on hover or focus, and on the open pinned one in front; never in a
    // collapsed sidebar.
    using crescent::SplitRowButtonDrawn;
    CHECK(SplitRowButtonDrawn(SplitRowButton::kArchive, false, true, false));
    CHECK(!SplitRowButtonDrawn(SplitRowButton::kArchive, false, false, false));
    CHECK(!SplitRowButtonDrawn(SplitRowButton::kArchive, true, false, false));
    CHECK(SplitRowButtonDrawn(SplitRowButton::kClose, true, false, false));
    CHECK(!SplitRowButtonDrawn(SplitRowButton::kClose, false, false, false));
    CHECK(SplitRowButtonDrawn(SplitRowButton::kClose, false, true, false));
    CHECK(!SplitRowButtonDrawn(SplitRowButton::kClose, true, true, true));
    CHECK(!SplitRowButtonDrawn(SplitRowButton::kNone, true, true, false));
    CHECK(std::u16string(crescent::SplitRowButtonName(SplitRowButton::kClose, false)) == u"Close This Item");
    CHECK(std::u16string(crescent::SplitRowButtonName(SplitRowButton::kArchive, false)) == u"Archive These Tabs");
    CHECK(std::u16string(crescent::SplitRowButtonName(SplitRowButton::kArchive, true)) == u"Close These Tabs");
    CHECK(std::u16string(crescent::SplitPageCloseName(false)) == u"Archive This Tab");
    CHECK(std::u16string(crescent::SplitPageCloseName(true)) == u"Close This Tab");
    CHECK(crescent::SplitRowButtonNamesCloseKey(SplitRowButton::kClose, true));
    CHECK(!crescent::SplitRowButtonNamesCloseKey(SplitRowButton::kClose, false));
    CHECK(!crescent::SplitRowButtonNamesCloseKey(SplitRowButton::kArchive, false));
    // A pin on its own has a button too: "−" while its page is loaded, "×" once it is not (and not while another
    // window has the page open); none for a page of a split view (its row has the button) or a Favorite tile.
    {
      using crescent::PinRowButton;
      using crescent::PinRowButtonFor;
      CHECK(PinRowButtonFor({.pinned = true}) == PinRowButton::kUnload);
      CHECK(PinRowButtonFor({.pinned = true, .unloaded = true}) == PinRowButton::kRemove);
      CHECK(PinRowButtonFor({.pinned = true, .unloaded = true, .open_elsewhere = true}) == PinRowButton::kNone);
      CHECK(PinRowButtonFor({.pinned = true, .open_elsewhere = true}) == PinRowButton::kUnload);
      CHECK(PinRowButtonFor({.pinned = false, .unloaded = true}) == PinRowButton::kNone);  // a Today tab keeps its own close button
      CHECK(PinRowButtonFor({.pinned = true, .split = true}) == PinRowButton::kNone);
      CHECK(PinRowButtonFor({.pinned = true, .favorite = true}) == PinRowButton::kNone);
      // "−" only where the pin is kept: a page with no saved address (a data: tab) closes the pin outright.
      CHECK(PinRowButtonFor({.pinned = true, .no_saved_url = true}) == PinRowButton::kNone);
      // Only the first click of a run acts; a key or assistive technology always does.
      CHECK(crescent::PinRowPressActs(true, 1));
      CHECK(!crescent::PinRowPressActs(true, 2));
      CHECK(!crescent::PinRowPressActs(true, 3));
      CHECK(crescent::PinRowPressActs(false, 0));
      CHECK(std::u16string(crescent::PinRowButtonName(PinRowButton::kUnload)) == u"Close and Keep Pinned");
      CHECK(std::u16string(crescent::PinRowButtonName(PinRowButton::kRemove)) == u"Remove Pin");
      CHECK(std::u16string(crescent::PinRowButtonName(PinRowButton::kNone)).empty());
      // Drawn on hover or focus, and "−" on the pin in front; never in a collapsed sidebar.
      CHECK(crescent::PinRowButtonDrawn(PinRowButton::kUnload, false, true, false));
      CHECK(!crescent::PinRowButtonDrawn(PinRowButton::kUnload, false, false, false));
      CHECK(crescent::PinRowButtonDrawn(PinRowButton::kUnload, true, false, false));
      CHECK(crescent::PinRowButtonDrawn(PinRowButton::kRemove, false, true, false));
      CHECK(!crescent::PinRowButtonDrawn(PinRowButton::kRemove, true, false, false));
      CHECK(!crescent::PinRowButtonDrawn(PinRowButton::kUnload, true, true, true));
      CHECK(!crescent::PinRowButtonDrawn(PinRowButton::kNone, true, true, false));
      CHECK(crescent::PinRowButtonNamesCloseKey(PinRowButton::kUnload, true));
      CHECK(!crescent::PinRowButtonNamesCloseKey(PinRowButton::kUnload, false));
      CHECK(!crescent::PinRowButtonNamesCloseKey(PinRowButton::kRemove, true));
      // An unloaded pin shows no speaker (or other alert) of the page that was unloaded; a loaded pin and a Today tab keep theirs.
      CHECK(!crescent::PinRowShowsAlert(/*pinned=*/true, /*unloaded=*/true));
      CHECK(crescent::PinRowShowsAlert(true, false));
      CHECK(crescent::PinRowShowsAlert(false, false));
      CHECK(crescent::PinRowShowsAlert(false, true));
      // Every row of the expanded sidebar keeps its favicon, with its "−" or its speaker; only a one-icon row (collapsed
      // sidebar, Favorites tile) gives it up to a pin's alert indicator.
      CHECK(crescent::RowShowsFavicon(/*one_icon_row=*/false, /*pinned=*/true, /*alert_shown=*/true));    // the active pin that plays audio
      CHECK(crescent::RowShowsFavicon(false, true, false));
      CHECK(crescent::RowShowsFavicon(false, false, true));
      CHECK(crescent::RowShowsFavicon(true, true, false));
      CHECK(!crescent::RowShowsFavicon(true, true, true));
      CHECK(crescent::RowShowsFavicon(true, false, true));
    }
    // One press acts. The rest of a double click does nothing on a split view's
    // button, nor on another close button when it began on one; a run of presses
    // on other tabs' close buttons still closes them one by one.
    {
      crescent::CloseClicks clicks;
      CHECK(clicks.Acts(1, /*split=*/true));
      CHECK(!clicks.Acts(2, true));
      CHECK(!clicks.Acts(3, true));
      CHECK(!clicks.Acts(2, false));
      CHECK(!clicks.Acts(3, false));
      CHECK(clicks.Acts(1, false));
      CHECK(clicks.Acts(2, false));
      CHECK(clicks.Acts(3, false));
      CHECK(!clicks.Acts(2, true));
      CHECK(clicks.Acts(1, true));
    }
    // "−" turning into "×" under the pointer waits for it to leave.
    {
      using Button = SplitRowButton;
      crescent::ArchiveWait wait;
      wait.Became(Button::kNone, Button::kClose, /*under=*/true);
      CHECK(wait.Acts(Button::kClose, /*unmoved=*/false));
      CHECK(wait.Acts(Button::kClose, /*unmoved=*/true));
      wait.Became(Button::kClose, Button::kArchive, true);
      CHECK(!wait.Acts(Button::kArchive, false));
      wait.Became(Button::kArchive, Button::kArchive, false);
      CHECK(!wait.Acts(Button::kArchive, false));
      wait.Left();
      CHECK(wait.Acts(Button::kArchive, false));
      CHECK(!wait.Acts(Button::kArchive, true));
      // A button that comes to the pointer waits; one the pointer comes to does
      // not, unless that is still where the close was asked.
      wait.Entered(/*moved=*/false, /*at_close=*/false);
      CHECK(!wait.Acts(Button::kArchive, false));
      wait.Entered(/*moved=*/true, /*at_close=*/true);
      CHECK(!wait.Acts(Button::kArchive, false));
      wait.Entered(/*moved=*/true, /*at_close=*/false);
      CHECK(wait.Acts(Button::kArchive, false));
      wait.Became(Button::kArchive, Button::kClose, true);
      CHECK(wait.Acts(Button::kClose, true));
      // Away from the pointer, or a row that only now has a button: nothing to
      // wait for (a later arrival under the pointer says so itself).
      wait.Became(Button::kClose, Button::kArchive, /*under=*/false);
      CHECK(wait.Acts(Button::kArchive, false));
      crescent::ArchiveWait fresh;
      fresh.Became(Button::kNone, Button::kArchive, true);
      CHECK(fresh.Acts(Button::kArchive, false));
      CHECK(!fresh.Acts(Button::kArchive, true));
    }
    // A kept page, or one with no address to come back to, stays loaded.
    CHECK(crescent::SplitPageUnloads(true, false));
    CHECK(!crescent::SplitPageUnloads(true, true));
    CHECK(!crescent::SplitPageUnloads(false, false));
    // After a restart a pin waits to be opened, a pinned split view's pages as a
    // single pin does; the selected tab, a kept page and a Today tab load. A
    // split view's page with no saved address has none to wait with.
    using crescent::PinComesBackUnloaded;
    CHECK(PinComesBackUnloaded(/*pinned=*/true, /*split=*/true, /*selected=*/false, /*has_saved_url=*/true, false));
    CHECK(PinComesBackUnloaded(true, false, false, true, false));
    CHECK(PinComesBackUnloaded(true, false, false, false, false));
    CHECK(!PinComesBackUnloaded(true, true, false, false, false));
    CHECK(!PinComesBackUnloaded(true, true, false, true, /*kept_loaded=*/true));
    CHECK(!PinComesBackUnloaded(true, false, false, true, true));
    CHECK(!PinComesBackUnloaded(true, true, /*selected=*/true, true, false));
    CHECK(!PinComesBackUnloaded(true, false, true, true, false));
    CHECK(!PinComesBackUnloaded(false, true, false, true, false));
    CHECK(!PinComesBackUnloaded(false, false, false, true, false));
    // Only a page still to be unloaded keeps the row at "−": a kept page, or one
    // with no saved address, leaves the row free to offer "×".
    using crescent::SplitPageKeepsRowOpen;
    CHECK(SplitPageKeepsRowOpen(/*has_saved_url=*/true, /*kept_loaded=*/false, /*unloaded=*/false));
    CHECK(!SplitPageKeepsRowOpen(true, false, true));
    CHECK(!SplitPageKeepsRowOpen(true, true, false));
    CHECK(!SplitPageKeepsRowOpen(false, false, false));
    // A Today split view that is a whole tab group closes as that group.
    using crescent::SplitArchiveRoute;
    using crescent::SplitArchiveRouteFor;
    CHECK(SplitArchiveRouteFor(/*group_tabs=*/0, /*split_pages=*/2) == SplitArchiveRoute::kEntry);
    CHECK(SplitArchiveRouteFor(2, 2) == SplitArchiveRoute::kCloseWholeGroup);
    CHECK(SplitArchiveRouteFor(4, 4) == SplitArchiveRoute::kCloseWholeGroup);
    CHECK(SplitArchiveRouteFor(3, 2) == SplitArchiveRoute::kLeaveGroup);
    // Close commands: a pinned split view named at all closes whole and removes
    // nothing; a Today split view named whole and alone is archived as one; the
    // rest closes as before.
    using crescent::ClosingTab;
    using crescent::PlanClosingTabs;
    const ClosingTab pinned_page{.split = 1, .pinned = true, .split_size = 3};
    const ClosingTab today_page{.split = 2, .split_size = 2};
    const ClosingTab other_split{.split = 3, .split_size = 2};
    const ClosingTab single{};
    const ClosingTab single_pin{.pinned = true};
    auto plan = PlanClosingTabs({pinned_page});
    CHECK(plan.unload == std::vector<int>{1} && !plan.archive && plan.close.empty());
    plan = PlanClosingTabs({pinned_page, pinned_page, single, single_pin});
    CHECK(plan.unload == std::vector<int>{1} && !plan.archive && plan.close == std::vector<size_t>({2, 3}));
    plan = PlanClosingTabs({today_page, today_page});
    CHECK(plan.unload.empty() && plan.archive == 2 && plan.close.empty());
    plan = PlanClosingTabs({pinned_page, today_page, today_page});
    CHECK(plan.unload == std::vector<int>{1} && plan.archive == 2 && plan.close.empty());
    plan = PlanClosingTabs({today_page});
    CHECK(!plan.archive && plan.close == std::vector<size_t>{0});
    plan = PlanClosingTabs({today_page, today_page, single});
    CHECK(!plan.archive && plan.close.size() == 3);
    plan = PlanClosingTabs({today_page, other_split});
    CHECK(!plan.archive && plan.close.size() == 2);
    plan = PlanClosingTabs({single});
    CHECK(plan.unload.empty() && !plan.archive && plan.close == std::vector<size_t>{0});
    CHECK(PlanClosingTabs({}).close.empty());
    // One unit. A press anywhere on a split view shows the page it showed last,
    // and on the one the window shows keeps the page in front.
    CHECK_EQ(crescent::SplitPagePressShows(/*front=*/-1, /*shown_last=*/4), 4);
    CHECK_EQ(crescent::SplitPagePressShows(2, 4), 2);
    CHECK_EQ(crescent::SplitPagePressShows(0, 4), 0);
    CHECK(crescent::RestoreSelectedTabFirst(/*first_unloaded=*/true, /*first_in_split=*/false));
    CHECK(crescent::RestoreSelectedTabFirst(false, true));
    CHECK(!crescent::RestoreSelectedTabFirst(false, false));
    // What a session saves: the page shown last just after the newest, the
    // others as they were.
    CHECK_EQ(crescent::SplitSavedActiveTime({10, 30}, 0, 0), 31);
    CHECK_EQ(crescent::SplitSavedActiveTime({10, 30}, 1, 0), 30);
    CHECK_EQ(crescent::SplitSavedActiveTime({10, 30}, 0, 1), 10);
    CHECK_EQ(crescent::SplitSavedActiveTime({40, 30, 50}, 1, 1), 51);
    // Return and Space: a tab on its own that is not selected; a page of a split
    // view the window does not show, selected or not.
    using crescent::SplitKeyShowsPage;
    CHECK(SplitKeyShowsPage(/*selected=*/false, /*split=*/false, /*shown=*/false));
    CHECK(!SplitKeyShowsPage(true, false, false));
    CHECK(SplitKeyShowsPage(false, true, false));
    CHECK(SplitKeyShowsPage(true, true, false));
    CHECK(!SplitKeyShowsPage(true, true, true));
    CHECK(!SplitKeyShowsPage(false, true, true));
    // A folder row of two pages centred at 60 and 160: left of the first, the
    // indent, is the first's; between them the nearer; right of the last, its.
    CHECK_EQ(crescent::SplitRowPageAt({60, 160}, 0), 0);
    CHECK_EQ(crescent::SplitRowPageAt({60, 160}, 109), 0);
    CHECK_EQ(crescent::SplitRowPageAt({60, 160}, 111), 1);
    CHECK_EQ(crescent::SplitRowPageAt({60, 160}, 240), 1);
    CHECK_EQ(crescent::SplitRowPageAt({50, 100, 150}, 101), 1);
    CHECK_EQ(crescent::SplitRowPageAt({}, 5), -1);
    // The pointer highlights a split view the window does not show, whole.
    CHECK(crescent::SplitRowHoverShows(/*hovered=*/true, /*shown=*/false));
    CHECK(!crescent::SplitRowHoverShows(true, true));
    CHECK(!crescent::SplitRowHoverShows(false, false));
    // A tab on its own the same way; a Favorite is a tile, not a row.
    CHECK(crescent::TabRowHoverShows(/*hovered=*/true, /*shown=*/false, /*favorite=*/false));
    CHECK(!crescent::TabRowHoverShows(true, true, false));
    CHECK(!crescent::TabRowHoverShows(false, false, false));
    CHECK(!crescent::TabRowHoverShows(true, false, true));
    // One page's part only under the pointer or the keyboard on its own close
    // button: no mark for the page in front, none for a button that is not drawn.
    using crescent::SplitPartHighlighted;
    CHECK(SplitPartHighlighted(/*close_drawn=*/true, /*pointer_on_close=*/true, /*keyboard_on_close=*/false));
    CHECK(SplitPartHighlighted(true, false, true));
    CHECK(!SplitPartHighlighted(true, false, false));
    CHECK(!SplitPartHighlighted(false, true, true));
    CHECK_GT(crescent::SplitRowHoverAlpha(false), 0);
    CHECK_GT(crescent::SplitRowHoverAlpha(true), crescent::SplitRowHoverAlpha(false));
    CHECK_GT(crescent::SplitPartHighlightAlpha(false), crescent::SplitRowHoverAlpha(false));
    CHECK_GT(crescent::SplitPartHighlightAlpha(true), crescent::SplitRowHoverAlpha(true));
    // A middle click archives a Today split view whole, shown or not; the page's
    // own close button only one that is not shown; neither a pinned one.
    CHECK(crescent::SplitMiddleClickArchives(/*pinned=*/false));
    CHECK(!crescent::SplitMiddleClickArchives(true));
    CHECK(crescent::SplitCloseButtonArchives(/*pinned=*/false, /*shown=*/false));
    CHECK(!crescent::SplitCloseButtonArchives(false, true));
    CHECK(!crescent::SplitCloseButtonArchives(true, false));
    // The tab menu's close item.
    {
      using Wording = crescent::TabCloseWording;
      using crescent::TabMenuCloseWording;
      CHECK(TabMenuCloseWording({.one_split = true, .has_archive = true, .archivable = true}) == Wording::kArchiveItem);
      // In a group it leaves the group and is archived all the same.
      CHECK(TabMenuCloseWording({.one_split = true, .grouped = true, .has_archive = true, .archivable = true}) ==
            Wording::kArchiveItem);
      // A private window has no Archive; nor can it list a split view of browser pages.
      CHECK(TabMenuCloseWording({.one_split = true, .archivable = true}) == Wording::kCloseItem);
      CHECK(TabMenuCloseWording({.one_split = true, .has_archive = true}) == Wording::kCloseItem);
      CHECK(TabMenuCloseWording({.one_split = true, .pinned = true, .has_archive = true, .archivable = true}) ==
            Wording::kClose);
      CHECK(TabMenuCloseWording({.one_tab = true, .has_archive = true, .archivable = true}) == Wording::kArchiveTab);
      CHECK(TabMenuCloseWording({.one_tab = true, .archivable = true}) == Wording::kClose);
      CHECK(TabMenuCloseWording({.one_tab = true, .has_archive = true}) == Wording::kClose);
      // A tab of a tab group is archived all the same (the Archive lists a page closed out of a group), so the
      // item says so; where nothing is archived it keeps Chromium's word.
      CHECK(TabMenuCloseWording({.one_tab = true, .grouped = true, .has_archive = true, .archivable = true}) ==
            Wording::kArchiveTab);
      CHECK(TabMenuCloseWording({.one_tab = true, .grouped = true, .archivable = true}) == Wording::kClose);
      CHECK(TabMenuCloseWording({.one_tab = true, .grouped = true, .has_archive = true}) == Wording::kClose);
      CHECK(TabMenuCloseWording({.one_tab = true, .pinned = true, .grouped = true, .has_archive = true,
                                 .archivable = true}) == Wording::kClose);
      CHECK(TabMenuCloseWording({.one_tab = true, .pinned = true, .has_archive = true, .archivable = true}) ==
            Wording::kClose);
      // Several rows: Chromium's own word.
      CHECK(TabMenuCloseWording({.has_archive = true, .archivable = true}) == Wording::kClose);
      CHECK(std::u16string(crescent::TabCloseWords(Wording::kArchiveItem)) == u"Archive Item");
      CHECK(std::u16string(crescent::TabCloseWords(Wording::kCloseItem)) == u"Close Item");
      CHECK(std::u16string(crescent::TabCloseWords(Wording::kArchiveTab)) == u"Archive Tab");
      CHECK(!crescent::TabCloseWords(Wording::kClose));
    }
    // "Close Other Tabs" and "Close Tabs Below" say "Archive" where they
    // archive: in a window with an Archive, taking a tab it will list.
    {
      using crescent::CloseOthersArchives;
      using crescent::TakenTab;
      const TakenTab page{.listable = true}, browser_page{};
      const TakenTab part{.listable = true, .group = 1, .group_size = 2};
      const TakenTab other_part{.listable = true, .group = 1, .group_size = 2};
      const TakenTab browser_part{.group = 1, .group_size = 2};
      CHECK(CloseOthersArchives(/*has_archive=*/true, {page}));
      CHECK(CloseOthersArchives(true, {browser_page, page}));
      CHECK(!CloseOthersArchives(false, {page}));  // A private window.
      CHECK(!CloseOthersArchives(true, {}));
      CHECK(!CloseOthersArchives(true, {browser_page, browser_page}));
      // Some of a tab group's tabs leave it; the whole group is archived when
      // the Archive can list every page of it.
      CHECK(!CloseOthersArchives(true, {part}));
      CHECK(!CloseOthersArchives(true, {part, browser_page}));
      CHECK(CloseOthersArchives(true, {part, page}));
      CHECK(CloseOthersArchives(true, {part, other_part}));
      CHECK(!CloseOthersArchives(true, {part, browser_part}));
      CHECK(!CloseOthersArchives(true, {part, TakenTab{.listable = true, .group = 2, .group_size = 2}}));
      using Others = crescent::CloseOthers;
      using crescent::ArchiveOthersWords;
      using crescent::CloseOthersKind;
      CHECK(CloseOthersKind(/*others=*/true, /*vertical=*/true, /*right_to_left=*/false) == Others::kOthers);
      CHECK(CloseOthersKind(true, false, true) == Others::kOthers);
      CHECK(CloseOthersKind(false, true, false) == Others::kBelow);
      CHECK(CloseOthersKind(false, true, true) == Others::kBelow);
      CHECK(CloseOthersKind(false, false, false) == Others::kRight);
      CHECK(CloseOthersKind(false, false, true) == Others::kLeft);
      CHECK(std::u16string(ArchiveOthersWords(Others::kOthers)) == u"Archive Other Tabs");
      CHECK(std::u16string(ArchiveOthersWords(Others::kBelow)) == u"Archive Tabs Below");
      CHECK(std::u16string(ArchiveOthersWords(Others::kRight)) == u"Archive Tabs to the Right");
      CHECK(std::u16string(ArchiveOthersWords(Others::kLeft)) == u"Archive Tabs to the Left");
    }
    // Tabs closing together are one split view only when they are all of its
    // two to four pages.
    CHECK(crescent::SplitRecordedAsOne(/*closing=*/2, /*pages=*/2));
    CHECK(crescent::SplitRecordedAsOne(3, 3));
    CHECK(crescent::SplitRecordedAsOne(4, 4));
    CHECK(!crescent::SplitRecordedAsOne(2, 3));
    CHECK(!crescent::SplitRecordedAsOne(1, 1));
    CHECK(!crescent::SplitRecordedAsOne(5, 5));
    // A tab put back never lands between a split view's pages.
    {
      using crescent::PlaceOutsideSplits;
      const std::vector<std::string> places = {"", "a", "a", "a", "b", "b", ""};
      CHECK_EQ(PlaceOutsideSplits(places, 0), 0);
      CHECK_EQ(PlaceOutsideSplits(places, 1), 1);
      CHECK_EQ(PlaceOutsideSplits(places, 2), 4);
      CHECK_EQ(PlaceOutsideSplits(places, 3), 4);
      CHECK_EQ(PlaceOutsideSplits(places, 4), 4);
      CHECK_EQ(PlaceOutsideSplits(places, 5), 6);
      CHECK_EQ(PlaceOutsideSplits(places, 7), 7);
      CHECK_EQ(PlaceOutsideSplits(places, -1), -1);
      CHECK_EQ(PlaceOutsideSplits({}, 0), 0);
    }
    // A pin joining the Favorites goes after the last of them, never between a
    // pinned split view's pages.
    {
      using crescent::FavoriteJoinIndex;
      const crescent::FavoritePlace plain{}, favorite{.favorite = true}, left{.split = "s"}, right{.split = "s"};
      // [S1 S2] Favorite X: X stays after the Favorite.
      CHECK_EQ(FavoriteJoinIndex({left, right, favorite, plain}, 3), 3);
      CHECK_EQ(FavoriteJoinIndex({favorite, left, right, plain}, 3), 1);
      CHECK_EQ(FavoriteJoinIndex({left, right, plain}, 2), 0);
      CHECK_EQ(FavoriteJoinIndex({favorite, favorite, plain, plain}, 3), 2);
      // From before the Favorites it lands after them.
      CHECK_EQ(FavoriteJoinIndex({plain, favorite, favorite, plain}, 0), 2);
      CHECK_EQ(FavoriteJoinIndex({favorite, plain}, 1), 1);
      CHECK_EQ(FavoriteJoinIndex({plain}, 0), 0);
      const crescent::FavoritePlace odd{.favorite = true, .split = "s"};
      CHECK_EQ(FavoriteJoinIndex({odd, right, plain}, 2), 2);
    }
    // A pin dropped into the grid at a slot becomes that Favorite: after the Favorites before it, never inside a split view; a slot past the end,
    // or none (-1), is the end of the grid.
    {
      using crescent::FavoriteJoinIndex;
      using crescent::FavoriteSlotIndex;
      const crescent::FavoritePlace plain{}, favorite{.favorite = true}, left{.split = "s"}, right{.split = "s"};
      const std::vector<crescent::FavoritePlace> grid = {favorite, favorite, favorite, plain, favorite};  // the last is the pin that joins
      CHECK_EQ(FavoriteSlotIndex(grid, 4, 0), 0);
      CHECK_EQ(FavoriteSlotIndex(grid, 4, 1), 1);
      CHECK_EQ(FavoriteSlotIndex(grid, 4, 2), 2);
      CHECK_EQ(FavoriteSlotIndex(grid, 4, 3), 3);
      CHECK_EQ(FavoriteSlotIndex(grid, 4, 99), 3);
      CHECK_EQ(FavoriteSlotIndex(grid, 4, -1), FavoriteJoinIndex(grid, 4));
      // Two pins that join at slots 1 and 2 keep their order.
      CHECK_EQ(FavoriteSlotIndex({favorite, favorite, plain, plain}, 2, 1), 1);
      CHECK_EQ(FavoriteSlotIndex({favorite, favorite, favorite, plain}, 3, 2), 2);
      // From before the Favorites.
      CHECK_EQ(FavoriteSlotIndex({plain, favorite, favorite}, 0, 1), 1);
      CHECK_EQ(FavoriteSlotIndex({plain, favorite, favorite}, 0, 0), 0);
      // Between a pinned split view's pages is past them.
      const crescent::FavoritePlace odd{.favorite = true, .split = "s"};
      CHECK_EQ(FavoriteSlotIndex({odd, odd, favorite, plain}, 3, 1), 2);
      CHECK_EQ(FavoriteSlotIndex({left, right, plain}, 2, 0), 0);
      CHECK_EQ(FavoriteSlotIndex({plain}, 0, 0), 0);
    }
    std::cout << "SPLIT_ROW_PASS\n";
  }
}


// Keys on the sidebar's rows (crescent/sidebar_keys.h).
void SidebarKeys() {
  using namespace crescent;
  // Shift with an arrow extends the selection with tabs on top only.
  CHECK(ArrowExtendsTabSelection(/*sidebar=*/false));
  CHECK(!ArrowExtendsTabSelection(true));
  // Return shows a tab with tabs on top, where there is something to show; in
  // the sidebar, nothing.
  CHECK(TabReturnShows(/*sidebar=*/false, /*shows=*/true));
  CHECK(!TabReturnShows(false, false));
  CHECK(!TabReturnShows(true, true));
  CHECK(!TabReturnShows(true, false));
  // A row that is a button presses as buttons do, but never on Return.
  CHECK(SidebarRowKeyPresses(/*return_key=*/false, /*button_presses=*/true));
  CHECK(!SidebarRowKeyPresses(false, false));
  CHECK(!SidebarRowKeyPresses(true, true));
  CHECK(!SidebarRowKeyPresses(true, false));
  // Up and Down walk the controls that are no tab row, 1..6 going round, the
  // rows being 3, 4 and 6.
  const auto down = [](int at) { return at % 6 + 1; };
  const auto up = [](int at) { return at == 1 ? 6 : at - 1; };
  const auto row = [](int at) { return at == 3 || at == 4 || at == 6; };
  CHECK_EQ(SidebarArrowFocus(1, down, row), 2);
  CHECK_EQ(SidebarArrowFocus(2, down, row), 5);  // past two rows
  CHECK_EQ(SidebarArrowFocus(5, down, row), 1);  // past the last row, and round
  CHECK_EQ(SidebarArrowFocus(1, up, row), 5);
  CHECK_EQ(SidebarArrowFocus(5, up, row), 2);
  for (const int from : {3, 4, 6}) CHECK_EQ(SidebarArrowFocus(from, down, row), 0);  // from a row: nowhere
  CHECK_EQ(SidebarArrowFocus(2, down, [](int at) { return at != 2; }), 2);  // nothing but rows
  CHECK_EQ(SidebarArrowFocus(2, [](int) { return 0; }, row), 2);            // nowhere to go
  std::cout << "SIDEBAR_KEYS_PASS\n";
}

// Reopen Closed Tab on a split view partly open (crescent/split_rejoin.h).
void SplitRejoins() {
  using namespace crescent;
  const std::string a = "7a0c8f1e-0000-4000-8000-00000000000a", b = "7a0c8f1e-0000-4000-8000-00000000000b",
                    c = "7a0c8f1e-0000-4000-8000-00000000000c", d = "7a0c8f1e-0000-4000-8000-00000000000d",
                    e = "7a0c8f1e-0000-4000-8000-00000000000e";
  using Pages = std::vector<std::string>;
  // Kept with a closed page: two to four different identities.
  CHECK_EQ(WriteSplitPages({a, b}), a + "|" + b);
  CHECK(ReadSplitPages(WriteSplitPages({d, c, b, a})) == (Pages{d, c, b, a}));
  CHECK(WriteSplitPages({a}).empty());
  CHECK(WriteSplitPages({a, b, c, d, e}).empty());
  CHECK(WriteSplitPages({a, a}).empty());
  CHECK(WriteSplitPages({a, "not an identity"}).empty());
  CHECK(ReadSplitPages("").empty());
  CHECK(ReadSplitPages(a).empty());
  CHECK(ReadSplitPages(a + "|" + b + "|").empty());
  CHECK(ReadSplitPages(a + "|" + a).empty());
  CHECK(ReadSplitPages(a + "|" + b + "|" + c + "|" + d + "|" + e).empty());
  // The split view a record's pages were in: the longest list one of them kept
  // that has them all.
  CHECK(SplitLineup({b}, {{a, b}}) == (Pages{a, b}));
  CHECK(SplitLineup({b, c}, {{b, c}, {a, b, c}}) == (Pages{a, b, c}));
  CHECK(SplitLineup({b, c}, {{a, b, c}, {b, c}}) == (Pages{a, b, c}));
  // A longer list without every page of the record is another split view's.
  CHECK(SplitLineup({b, c}, {{b, d, e}, {b, c}}) == (Pages{b, c}));
  // Without any list, the record's own pages; one page is no split view.
  CHECK(SplitLineup({a, b}, {}) == (Pages{a, b}));
  CHECK(SplitLineup({a}, {}).empty());
  CHECK(SplitLineup({a}, {{b, c}}).empty());
  // The open pages take the others when all are here and one stands alone, or
  // they are one split view with no other page.
  const RejoinOpenPage alone{.here = true}, away{.here = false};
  const RejoinOpenPage in_two{.here = true, .split = "s", .split_size = 2};
  CHECK(RejoinAnswerFor({}) == RejoinAnswer::kNone);
  CHECK(RejoinAnswerFor({alone}) == RejoinAnswer::kJoin);
  CHECK(RejoinAnswerFor({away}) == RejoinAnswer::kOwnSplit);
  CHECK(RejoinAnswerFor({in_two, in_two}) == RejoinAnswer::kJoin);
  // One open page in a split view with a page that is not of this one.
  CHECK(RejoinAnswerFor({in_two}) == RejoinAnswer::kOwnSplit);
  CHECK(RejoinAnswerFor({{.here = true, .split = "s", .split_size = 3}, {.here = true, .split = "s", .split_size = 3}}) ==
        RejoinAnswer::kOwnSplit);
  // Open pages standing apart, or in two split views, or one of them elsewhere.
  CHECK(RejoinAnswerFor({alone, alone}) == RejoinAnswer::kOwnSplit);
  CHECK(RejoinAnswerFor({in_two, {.here = true, .split = "t", .split_size = 2}}) == RejoinAnswer::kOwnSplit);
  CHECK(RejoinAnswerFor({in_two, alone}) == RejoinAnswer::kOwnSplit);
  CHECK(RejoinAnswerFor({in_two, {.here = false, .split = "s", .split_size = 2}}) == RejoinAnswer::kOwnSplit);
  // Each page brought back goes after the nearest one before it in the split
  // view; the open ones keep their places.
  CHECK(RejoinedOrder({a, c}, {a, b, c}, {b}) == (Pages{a, b, c}));
  CHECK(RejoinedOrder({b, c}, {a, b, c}, {a}) == (Pages{a, b, c}));
  CHECK(RejoinedOrder({a}, {a, b, c, d}, {b, c, d}) == (Pages{a, b, c, d}));
  CHECK(RejoinedOrder({c}, {a, b, c, d}, {a, b, d}) == (Pages{a, b, c, d}));
  CHECK(RejoinedOrder({c, a}, {a, b, c}, {b}) == (Pages{c, a, b}));
  CHECK(RejoinedOrder({}, {a, b, c}, {c, a}) == (Pages{a, c}));
  // A page of the split view that does not come back stays out.
  CHECK(RejoinedOrder({a}, {a, b, c}, {c}) == (Pages{a, c}));
  // Two pages keep their widths, also when they changed places.
  CHECK_EQ(RejoinedRatio({a, b}, {a, b}, 0.25), 0.25);
  CHECK_EQ(RejoinedRatio({b, a}, {a, b}, 0.25), 0.75);
  CHECK_EQ(RejoinedRatio({a, b}, {a, b, c}, 0.25), 0.5);
  CHECK_EQ(RejoinedRatio({a, b, c}, {a, b, c}, 0.25), 0.5);
  // A split view's layout is kept by each page, so the page left over when another is brought back alone can still
  // rejoin it with its own divider and orientation (Chromium's record of it goes with the split view).
  {
    using crescent::ReadSplitLayout;
    using crescent::SplitLayoutMark;
    using crescent::WriteSplitLayout;
    for (const SplitLayoutMark& layout : {SplitLayoutMark{true, 0.25}, SplitLayoutMark{false, 0.75}, SplitLayoutMark{false, 0.5},
                                          SplitLayoutMark{true, 0.1}, SplitLayoutMark{true, 0.9}}) {
      const std::string value = WriteSplitLayout(layout);
      CHECK(!value.empty() && ReadSplitLayout(value) == layout) << value;
    }
    CHECK(WriteSplitLayout({true, 0.25}) == "stacked:0.25" && WriteSplitLayout({false, 0.75}) == "side:0.75");
    // Anything else is no layout: the pages rejoin with Chromium's defaults, as before.
    for (const char* bad : {"", "stacked", "stacked:", "side:abc", "side:0", "side:1", "side:-0.5", "stacked:nan", "stacked:inf",
                            "diagonal:0.5", "stacked:0.5:0.5", "STACKED:0.5", "side:1e308"}) {
      CHECK(!ReadSplitLayout(bad)) << bad;
    }
    CHECK(WriteSplitLayout({true, 0.0}).empty() && WriteSplitLayout({true, 1.0}).empty() && WriteSplitLayout({false, -1}).empty());
    CHECK(!ReadSplitLayout(std::string(100, 'x')));
    // Of two pages made again in the order they had, the first keeps its share; changed places, it is the second's.
    const std::vector<std::string> lineup = {"a", "b"};
    CHECK(crescent::RejoinedRatio({"a", "b"}, lineup, 0.25) == 0.25 && crescent::RejoinedRatio({"b", "a"}, lineup, 0.25) == 0.75);
  }
  std::cout << "SPLIT_REJOIN_PASS\n";
}

// The one-time "try tabs on the left" bubble (crescent/tabs_left_tip_policy.h).
void TabsLeftTipRules() {
  using namespace crescent;
  // A tab shows none of its name without a drawn title most of a letter wide.
  CHECK(TabShowsNoName(false, 80));
  CHECK(TabShowsNoName(true, 0));
  CHECK(TabShowsNoName(true, 5));
  CHECK(!TabShowsNoName(true, 6));
  // Due once, in a normal window in front with tabs on top and nothing else up,
  // when more than half of the Today tabs show no name.
  const TabsLeftTipWindow due{.normal = true, .tabs_on_top = true, .in_front = true, .today_tabs = 10, .nameless = 6};
  CHECK(TabsLeftTipDue(due));
  const auto with = [&due](auto change) {
    TabsLeftTipWindow window = due;
    change(window);
    return TabsLeftTipDue(window);
  };
  CHECK(!with([](TabsLeftTipWindow& w) { w.shown_before = true; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.normal = false; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.off_the_record = true; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.tabs_on_top = false; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.in_front = false; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.popup_open = true; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.nameless = 5; }));  // Half is not more than half.
  CHECK(!with([](TabsLeftTipWindow& w) { w.nameless = 0; }));
  CHECK(!with([](TabsLeftTipWindow& w) { w.today_tabs = 0, w.nameless = 0; }));
  CHECK(with([](TabsLeftTipWindow& w) { w.today_tabs = 11, w.nameless = 6; }));
  CHECK(with([](TabsLeftTipWindow& w) { w.today_tabs = 1, w.nameless = 1; }));
  // The film: the crowded strip, the panel with a row pinned, the panel hidden
  // and back, and the strip again.
  const auto start = TabsLeftTipFrameAt(0);
  CHECK(start.top == 1 && start.panel == 0 && start.page_up == 0 && start.pinned == 0);
  CHECK(start.pin_keys == 0 && start.side_keys == 0 && start.step == 0);
  const auto open = TabsLeftTipFrameAt(0.30);
  CHECK(open.top == 0 && open.panel == 1 && open.page_up == 1 && open.pinned == 0 && open.step == 0);
  const auto pin = TabsLeftTipFrameAt(0.44);
  CHECK(pin.pin_keys == 1 && pin.pin_press == 1 && pin.side_keys == 0 && pin.step == 1);
  CHECK(TabsLeftTipFrameAt(0.54).pinned == 1);
  const auto hide = TabsLeftTipFrameAt(0.63);
  CHECK(hide.side_keys == 1 && hide.side_press == 1 && hide.panel == 1 && hide.step == 2);
  CHECK(TabsLeftTipFrameAt(0.70).panel == 0);
  CHECK_EQ(TabsLeftTipFrameAt(0.80).side_press, 1);
  CHECK(TabsLeftTipFrameAt(0.86).panel == 1);
  const auto end = TabsLeftTipFrameAt(1);
  CHECK(end.top == 1 && end.panel == 0 && end.page_up == 0 && end.pinned == 0 && end.step == 0);
  // Held still: the panel open, a row pinned, no keys and no line lit.
  const auto still = TabsLeftTipStillFrame();
  CHECK(still.panel == 1 && still.pinned == 1 && still.top == 0 && still.step == -1);
  CHECK(still.pin_keys == 0 && still.pin_press == 0 && still.side_keys == 0 && still.side_press == 0);
  // It loops every nine seconds.
  CHECK_EQ(TabsLeftTipMoment(base::TimeDelta()), 0.0);
  CHECK_EQ(TabsLeftTipMoment(base::Seconds(4.5)), 0.5);
  CHECK_EQ(TabsLeftTipMoment(base::Seconds(9)), 0.0);
  CHECK_EQ(TabsLeftTipMoment(base::Seconds(13.5)), 0.5);
  // The sidebar's side: the right where it is set there, and right-to-left.
  CHECK(!TabsLeftTipOnRight(/*set_right=*/false, /*right_to_left=*/false));
  CHECK(TabsLeftTipOnRight(true, false));
  CHECK(TabsLeftTipOnRight(false, true));
  CHECK(TabsLeftTipOnRight(true, true));
  CHECK(std::u16string_view(TabsLeftTipSubtitle(false)) == u"Try tabs on the left.");
  CHECK(std::u16string_view(TabsLeftTipSubtitle(true)) == u"Try tabs on the right.");
  CHECK(std::u16string_view(TabsLeftTipFilmName(false)).find(u"panel on the left ") != std::u16string_view::npos);
  CHECK(std::u16string_view(TabsLeftTipFilmName(true)).find(u"panel on the right ") != std::u16string_view::npos);
  CHECK_EQ(TabsLeftTipPlace(6, 126, 314, /*mirrored=*/false), 6.f);
  CHECK_EQ(TabsLeftTipPlace(0, 126, 314, true), 188.f);  // the panel against the right edge
  CHECK_EQ(TabsLeftTipPlace(-130, 126, 314, true), 318.f);  // and hidden past it
  std::cout << "TABS_LEFT_TIP_PASS\n";
}

// Split views closing as one (crescent/split_close_ledger.h).
void SplitCloses() {
  using crescent::SplitCloseLedger;
  const base::TimeTicks now = base::TimeTicks() + base::Hours(1);
  {
    // Two pages are asked in turn, told to close, and the close is complete
    // when both have reported.
    SplitCloseLedger ledger;
    const auto close = ledger.Begin("a", {1, 2});
    CHECK(close);
    CHECK_EQ(ledger.Under("a"), close);
    CHECK_EQ(ledger.Under("b"), 0u);
    CHECK_EQ(ledger.Next(close), 1u);
    ledger.Asking(close, 1);
    CHECK_EQ(ledger.Asked(close), 1u);
    auto answer = ledger.Answered(1, /*proceed=*/true);
    CHECK(answer.owed);
    CHECK_EQ(answer.close, close);
    CHECK(!ledger.Answered(1, true).owed);
    // Asked again while the second page is asked: nothing more begins, and
    // that page's answer still reaches the close that asked.
    CHECK_EQ(ledger.Next(close), 2u);
    ledger.Asking(close, 2);
    CHECK_EQ(ledger.Begin("a", {1, 2}), 0u);
    CHECK_EQ(ledger.Under("a"), close);
    CHECK_EQ(ledger.Asked(close), 2u);
    answer = ledger.Answered(2, true);
    CHECK_EQ(answer.close, close);
    CHECK_EQ(ledger.Next(close), 0u);
    CHECK(ledger.Agreed(close) == std::vector<SplitCloseLedger::Page>({1, 2}));
    CHECK(!ledger.Waiting(close));
    ledger.Tell(close, {1, 2}, now);
    CHECK(ledger.Waiting(close));
    // Asked again while their unload handlers run: nothing more begins.
    CHECK_EQ(ledger.Begin("a", {1, 2}), 0u);
    auto report = ledger.Closed(1, now);
    CHECK(report.held);
    CHECK_EQ(report.done, 0u);
    CHECK_EQ(ledger.Begin("a", {2}), 0u);
    report = ledger.Closed(2, now);
    CHECK(report.held);
    CHECK_EQ(report.done, close);
    // A page whose handlers overran is reported twice: it stays both times, and
    // the second report completes nothing.
    report = ledger.Closed(1, now + base::Seconds(2));
    CHECK(report.held);
    CHECK_EQ(report.done, 0u);
    ledger.End(close);
    CHECK(ledger.Closed(2, now + base::Seconds(2)).held);
    CHECK(!ledger.IsOpen(close));
    const auto next = ledger.Begin("a", {1});
    CHECK(next && next != close);
  }
  {
    // A close that ended before a page reported (the deadline, or one called
    // off): the late report is still held, and completes no newer close.
    SplitCloseLedger ledger;
    const auto first = ledger.Begin("a", {});
    ledger.Tell(first, {1, 2}, now);
    CHECK(ledger.Closed(1, now).held);
    ledger.End(first);
    const auto second = ledger.Begin("a", {});
    ledger.Tell(second, {3}, now);
    const auto late = ledger.Closed(2, now + base::Seconds(8));
    CHECK(late.held);
    CHECK_EQ(late.done, 0u);
    CHECK(ledger.Waiting(second));
    CHECK_EQ(ledger.Closed(3, now + base::Seconds(8)).done, second);
  }
  {
    // A report that comes much later is not the one the page was told to send,
    // and what is too old is forgotten.
    SplitCloseLedger ledger;
    ledger.Tell(ledger.Begin("a", {}), {1, 2}, now);
    CHECK(!ledger.Closed(1, now + crescent::kSplitCloseLateReport + base::Seconds(1)).held);
    CHECK(!ledger.Tracks(1));
    ledger.Expire(now + base::Seconds(30));
    CHECK(ledger.Tracks(2));
    ledger.Expire(now + crescent::kSplitCloseLateReport + base::Seconds(1));
    CHECK(!ledger.Tracks(2));
    // A question still waits however long it takes.
    const auto asking = ledger.Begin("b", {3});
    ledger.Next(asking);
    ledger.Asking(asking, 3);
    ledger.Expire(now + base::Days(1));
    CHECK_EQ(ledger.Answered(3, true).close, asking);
  }
  {
    // A question whose close is over: its answer is held, and moves nothing.
    SplitCloseLedger ledger;
    const auto close = ledger.Begin("a", {1});
    CHECK_EQ(ledger.Next(close), 1u);
    ledger.Asking(close, 1);
    ledger.End(close);
    const auto answer = ledger.Answered(1, true);
    CHECK(answer.owed);
    CHECK_EQ(answer.close, 0u);
    // A page that stays does not count as agreed.
    const auto other = ledger.Begin("a", {2});
    ledger.Next(other);
    ledger.Asking(other, 2);
    CHECK_EQ(ledger.Answered(2, false).close, other);
    CHECK(ledger.Agreed(other).empty());
    // A page that needed no question owes nothing.
    ledger.Asking(other, 3);
    ledger.Unasked(other, 3);
    CHECK_EQ(ledger.Asked(other), 0u);
    CHECK(!ledger.Answered(3, true).owed);
  }
  {
    // A page the person closes on its own owes the split view nothing.
    SplitCloseLedger ledger;
    const auto close = ledger.Begin("a", {1});
    ledger.Tell(close, {1}, now);
    ledger.End(close);
    CHECK_EQ(ledger.Forget(1), 0u);
    CHECK(!ledger.Closed(1, now).held);
  }
  {
    // A page that closes on its own while it is asked: its answer will not
    // reach the close, which is handed back to be called off.
    SplitCloseLedger ledger;
    const auto close = ledger.Begin("a", {1, 2});
    ledger.Next(close);
    ledger.Asking(close, 1);
    CHECK_EQ(ledger.Forget(1), close);
    CHECK(!ledger.Answered(1, false).owed);
    CHECK(!ledger.Tracks(1));
    ledger.End(close);
    CHECK_EQ(ledger.Under("a"), 0u);
    CHECK(ledger.Begin("a", {1, 2}));
    // One that had answered, or whose close is over, hands nothing back.
    const auto other = ledger.Begin("b", {3, 4});
    ledger.Next(other);
    ledger.Asking(other, 3);
    CHECK_EQ(ledger.Answered(3, true).close, other);
    CHECK_EQ(ledger.Forget(3), 0u);
    ledger.Next(other);
    ledger.Asking(other, 4);
    ledger.End(other);
    CHECK_EQ(ledger.Forget(4), 0u);
    CHECK_EQ(ledger.Forget(9), 0u);
  }
  {
    // A page that joins the split view while it is asked is asked after the
    // rest; the next page can be seen without taking it.
    SplitCloseLedger ledger;
    const auto close = ledger.Begin("a", {1});
    CHECK_EQ(ledger.Peek(close), 1u);
    CHECK_EQ(ledger.Next(close), 1u);
    CHECK_EQ(ledger.Peek(close), 0u);
    ledger.Add(close, 2);
    CHECK_EQ(ledger.Peek(close), 2u);
    CHECK_EQ(ledger.Peek(close), 2u);
    CHECK_EQ(ledger.Next(close), 2u);
    CHECK_EQ(ledger.Next(close), 0u);
    ledger.End(close);
    ledger.Add(close, 3);
    CHECK_EQ(ledger.Peek(close), 0u);
  }
  {
    // Another document, or no page any more: a question's close is lost. The
    // old document may still answer, so that answer stays owed and closes
    // nothing. A page told to close may still report.
    SplitCloseLedger ledger;
    const auto asking = ledger.Begin("a", {1});
    ledger.Next(asking);
    ledger.Asking(asking, 1);
    CHECK_EQ(ledger.Replaced(1, now), asking);
    ledger.End(asking);
    // Asked again at once, the two answers could not be told apart: a new close
    // waits a moment for the old one.
    CHECK(ledger.OldAnswerDue(1, now + base::Milliseconds(500)));
    CHECK(!ledger.OldAnswerDue(1, now + crescent::kSplitCloseOldAnswer));
    // It is kept however often closes are swept, until it cannot come.
    ledger.Expire(now + base::Seconds(30));
    CHECK(ledger.Tracks(1));
    const auto late = ledger.Answered(1, true);
    CHECK(late.owed);
    CHECK_EQ(late.close, 0u);
    CHECK(!ledger.Answered(1, true).owed);
    CHECK(!ledger.OldAnswerDue(1, now));
    CHECK(!ledger.Tracks(1));
    // A page asked by a close that waits is not one whose old answer is due.
    const auto again = ledger.Begin("a", {1});
    ledger.Next(again);
    ledger.Asking(again, 1);
    CHECK(!ledger.OldAnswerDue(1, now));
    CHECK_EQ(ledger.Replaced(1, now), again);
    ledger.End(again);
    // Asked again later, the new question is the one that counts.
    const auto later = ledger.Begin("a", {1});
    ledger.Next(later);
    ledger.Asking(later, 1);
    CHECK(!ledger.OldAnswerDue(1, now));
    ledger.Expire(now + base::Days(1));
    CHECK_EQ(ledger.Answered(1, true).close, later);
    ledger.End(later);
    // One that never comes is forgotten.
    const auto never = ledger.Begin("a", {6});
    ledger.Next(never);
    ledger.Asking(never, 6);
    CHECK_EQ(ledger.Replaced(6, now), never);
    ledger.End(never);
    ledger.Expire(now + crescent::kSplitCloseLateReport + base::Seconds(1));
    CHECK(!ledger.Tracks(6));
    const auto telling = ledger.Begin("b", {});
    ledger.Tell(telling, {2, 3}, now);
    CHECK_EQ(ledger.Replaced(2, now), 0u);
    CHECK(ledger.Closed(2, now).held);
    auto gone = ledger.Destroyed(3);
    CHECK_EQ(gone.done, telling);
    CHECK_EQ(gone.lost, 0u);
    CHECK(!ledger.Tracks(3));
    const auto third = ledger.Begin("c", {4});
    ledger.Next(third);
    ledger.Asking(third, 4);
    gone = ledger.Destroyed(4);
    CHECK_EQ(gone.lost, third);
    CHECK_EQ(gone.done, 0u);
    CHECK_EQ(ledger.Destroyed(9).lost, 0u);
  }
  static_assert(crescent::kSplitCloseDeadline > base::Milliseconds(500));
  std::cout << "SPLIT_CLOSE_PASS\n";
}

void MoveToPolicy() {
  using crescent::MoveFolder;
  // Work: Clients > (Invoices > 2026, Contracts), Tools > Docs; Reading. A stray whose parent is gone.
  const std::vector<MoveFolder> folders = {
      {"clients", "", u"Clients"}, {"invoices", "clients", u"Invoices"}, {"y2026", "invoices", u"2026"},
      {"contracts", "clients", u"Contracts"}, {"tools", "", u"Tools"}, {"docs", "tools", u"Docs"},
      {"reading", "", u"Reading"}, {"lost", "missing", u"Invoices lost"}};
  // Closed: only the top level. Open Clients: its two folders follow it.
  auto rows = crescent::MoveTreeRows(folders, {}, "");
  CHECK_EQ(rows.size(), size_t{3});
  CHECK(rows[0].id == "clients" && rows[0].has_children && !rows[0].open && rows[0].depth == 0);
  CHECK(rows[2].id == "reading" && !rows[2].has_children);
  rows = crescent::MoveTreeRows(folders, {"clients", "invoices"}, "y2026");
  CHECK_EQ(rows.size(), size_t{6});
  CHECK(rows[1].id == "invoices" && rows[1].open && rows[1].depth == 1);
  CHECK(rows[2].id == "y2026" && rows[2].depth == 2 && rows[2].current);
  CHECK(rows[3].id == "contracts" && rows[3].depth == 1);
  CHECK(rows[4].id == "tools" && rows[5].id == "reading");
  // An open folder that is not on the list changes nothing; a cycle can't loop.
  CHECK_EQ(crescent::MoveTreeRows(folders, {"nope"}, "").size(), size_t{3});
  const std::vector<MoveFolder> loop = {{"a", "b", u"A"}, {"b", "a", u"B"}};
  CHECK(crescent::MoveTreeRows(loop, {"a", "b"}, "").empty());
  // What opens to show the tab's own folder: its ancestors, not itself.
  const auto path = crescent::MoveAncestors(folders, "y2026");
  CHECK(path == (std::set<std::string>{"invoices", "clients"}));
  CHECK(crescent::MoveAncestors(folders, "clients").empty());
  CHECK(crescent::MoveAncestors(folders, "nope").empty());
  // Paths, and a long one keeps its ends.
  CHECK(crescent::MovePathText(crescent::MoveSegments(folders, "y2026")) == u"Clients / Invoices / 2026");
  CHECK(crescent::MovePathText({u"CB", u"Research Notes", u"Reading list", u"Tools"}, 20) == u"CB / … / Tools");
  CHECK(crescent::MovePathText({u"CB", u"A rather long folder name"}, 10) == u"CB / A rather long folder name");
  // Typing: names that start with it, then hold it, then folders inside a match.
  auto found = crescent::FilterMoveFolders(folders, u"inv");
  CHECK_EQ(found.size(), size_t{2});  // Invoices, then 2026 (inside it); "Invoices lost" is unreachable.
  CHECK(found[0].id == "invoices" && found[0].path == u"Clients");
  CHECK(found[1].id == "y2026" && found[1].path == u"Clients / Invoices");
  found = crescent::FilterMoveFolders(folders, u"  CLIENT ");
  CHECK(found.size() == 4 && found[0].id == "clients");  // Itself first, then Invoices, Contracts, 2026.
  CHECK(crescent::FilterMoveFolders(folders, u"").empty());
  CHECK(crescent::FilterMoveFolders(folders, u"   ").empty());
  CHECK(crescent::FilterMoveFolders(folders, u"zzz").empty());
  // The tab's own folder is found but marked, so the panel greys it.
  found = crescent::FilterMoveFolders(folders, u"contracts", "contracts");
  CHECK(found.size() == 1 && found[0].current);
  // Case and accents fold as the locale does.
  const std::vector<MoveFolder> accents = {{"c", "", u"Café"}, {"d", "", u"CAFETERIA"}};
  CHECK_EQ(crescent::FilterMoveFolders(accents, u"caf").size(), size_t{2});
  CHECK_EQ(crescent::FilterMoveFolders(accents, u"café").size(), size_t{1});
  // A long list stops at the cap.
  std::vector<MoveFolder> many;
  for (size_t i = 0; i < 100; ++i) many.push_back({"f" + std::to_string(i), "", u"Folder " + base::NumberToString16(i)});
  CHECK_EQ(crescent::FilterMoveFolders(many, u"folder").size(), crescent::kMoveMaxMatches);
  // Recents: newest first, each once, capped; the panel shows three that still exist, not the tab's own folder.
  std::vector<std::string> recent;
  for (const char* id : {"clients", "tools", "clients", "reading", "invoices"}) crescent::PushMoveRecent(recent, id);
  CHECK((recent == std::vector<std::string>{"invoices", "reading", "clients", "tools"}));
  crescent::PushMoveRecent(recent, "");
  CHECK_EQ(recent.size(), size_t{4});
  for (size_t i = 0; i < 40; ++i) crescent::PushMoveRecent(recent, "x" + std::to_string(i));
  CHECK_EQ(recent.size(), crescent::kMoveRecentKept);
  const std::vector<std::string> kept = {"gone", "invoices", "reading", "clients", "tools"};
  const std::set<std::string> live = {"invoices", "reading", "clients", "tools"};
  CHECK((crescent::MoveRecentFor(kept, live) == std::vector<std::string>{"invoices", "reading", "clients"}));
  CHECK((crescent::MoveRecentFor(kept, live, "invoices") == std::vector<std::string>{"reading", "clients", "tools"}));
  CHECK(crescent::MoveRecentFor({}, live).empty());
  // The Move To submenu's Space entries. A pin in Work's Clients folder:
  crescent::MoveFacts pin;
  pin.profile = "P1";
  pin.space = "work";
  pin.folder = "clients";
  pin.any_pinned = pin.all_pinned = true;
  CHECK(crescent::MovePinTopEnabled(pin, "P1", "work", false));       // in a folder: the top level of its Space is a move
  CHECK(crescent::MovePinTopEnabled(pin, "P1", "home", false));
  CHECK(!crescent::MoveKeepTodayShown(pin, "P1", "home", false));     // a pin never goes back to Today
  CHECK_EQ(crescent::MoveCurrentFolder(pin, "P1", "work"), std::string("clients"));
  CHECK_EQ(crescent::MoveCurrentFolder(pin, "P1", "home"), std::string());
  // A pin already at the top level of Work: nothing to move, unless it is to be reminded.
  crescent::MoveFacts top = pin;
  top.folder.clear();
  CHECK(!crescent::MovePinTopEnabled(top, "P1", "work", false));
  CHECK(crescent::MovePinTopEnabled(top, "P1", "work", true));
  CHECK(crescent::MovePinTopEnabled(top, "P1", "home", false));
  // A Today tab: "Keep in Today" in another Space only, and not with a reminder (a reminder pins).
  crescent::MoveFacts today;
  today.profile = "P1";
  today.space = "work";
  CHECK(!crescent::MoveKeepTodayShown(today, "P1", "work", false));
  CHECK(crescent::MoveKeepTodayShown(today, "P1", "home", false));
  CHECK(!crescent::MoveKeepTodayShown(today, "P1", "home", true));
  CHECK(crescent::MovePinTopEnabled(today, "P1", "work", false));
  // Tabs pinned in different places have no current folder.
  crescent::MoveFacts mixed = pin;
  mixed.uniform = false;
  CHECK_EQ(crescent::MoveCurrentFolder(mixed, "P1", "work"), std::string());
  CHECK(crescent::MovePinTopEnabled(mixed, "P1", "work", false));
  // A Space of another Profile with the same id (a restored or imported Profile may hold one) is another Space: the
  // tab is not "here" in it, its top level is a place to go to, its folder is not the tab's folder, and Today may keep the tab.
  CHECK(crescent::MoveHere(top, "P1", "work"));
  CHECK(!crescent::MoveHere(top, "P2", "work"));
  CHECK(crescent::MovePinTopEnabled(top, "P2", "work", false));
  CHECK_EQ(crescent::MoveCurrentFolder(pin, "P2", "work"), std::string());
  CHECK(crescent::MoveKeepTodayShown(today, "P2", "work", false));
  CHECK(!crescent::MoveKeepTodayShown(today, "P1", "work", false));
  // The list: the footer row's order, every Space of every Profile once; Profiles whose Spaces are not known are left out.
  using crescent::MoveRowEntry;
  const std::vector<MoveRowEntry> row = {{"P2", "a"}, {"P1", "work"}, {"P3", ""}, {"P1", "home"}, {"P4", "z"}, {"P2", "a"}};
  CHECK((crescent::MoveListedSpaces(row, "P1", {"work", "home"}) ==
         std::vector<MoveRowEntry>{{"P2", "a"}, {"P1", "work"}, {"P1", "home"}, {"P4", "z"}}));
  // A row without the tab's own Profile: its Spaces first, as the menu always had them.
  CHECK((crescent::MoveListedSpaces({{"P2", "a"}}, "P1", {"work", "home"}) ==
         std::vector<MoveRowEntry>{{"P1", "work"}, {"P1", "home"}, {"P2", "a"}}));
  // One Profile: exactly its own Spaces.
  CHECK((crescent::MoveListedSpaces({{"P1", "work"}, {"P1", "home"}}, "P1", {"work", "home"}) ==
         std::vector<MoveRowEntry>{{"P1", "work"}, {"P1", "home"}}));
  CHECK(crescent::MoveListedSpaces({}, "P1", {}).empty());
  // Which Spaces are places: not drafts; another Profile's only when loaded and ordinary.
  CHECK(crescent::MoveSpaceListed(false, true, true, true));
  CHECK(!crescent::MoveSpaceListed(true, true, true, true));
  CHECK(crescent::MoveSpaceListed(false, false, true, true));
  CHECK(!crescent::MoveSpaceListed(false, false, false, true));
  CHECK(!crescent::MoveSpaceListed(false, false, true, false));
  CHECK(crescent::MoveSpacePickable(true, false));
  CHECK(crescent::MoveSpacePickable(false, true));
  CHECK(!crescent::MoveSpacePickable(false, false));
  // Its name: "Work  —  Home" in another Profile, else just the name.
  CHECK(crescent::MoveSpaceTitle(u"Work", u"Home", true) == u"Work  \u2014  Home");
  CHECK(crescent::MoveSpaceTitle(u"Work", u"Home", false) == u"Work");
  CHECK(crescent::MoveSpaceTitle(u"Work", u"", true) == u"Work");
  // The window follows a move to another Profile unless it is a reminder or the move stays in the Profile.
  CHECK(crescent::MoveWindowFollows(true, false));
  CHECK(!crescent::MoveWindowFollows(true, true));
  CHECK(!crescent::MoveWindowFollows(false, false));
  // The page it opens on: the one that was in front, else the first awake; none when all sleep.
  using crescent::MovedPage;
  CHECK(crescent::MovePageToShow({{false, false}, {true, false}, {false, false}}) == std::optional<size_t>(1));
  CHECK(crescent::MovePageToShow({{false, true}, {true, true}, {false, false}}) == std::optional<size_t>(2));
  CHECK(crescent::MovePageToShow({{false, false}, {false, false}}) == std::optional<size_t>(0));
  CHECK(!crescent::MovePageToShow({{true, true}, {false, true}}).has_value());
  CHECK(!crescent::MovePageToShow({}).has_value());
  // A copied row is looked at again before it is removed: any change in a page, a folder or the set of pages is a take-back; a window opened meanwhile (one more copy in the same state) is not.
  {
    using crescent::RowContent;
    using crescent::RowPageState;
    const std::string page_state = RowPageState("http://a/", true, "s", "f", "Name", "E", 0);
    RowContent copied;
    copied.pages["id1"] = {page_state};
    copied.folders["f"] = "{name:Reading}";
    RowContent now = copied;
    CHECK(!crescent::RowChangedSinceCopy(copied, now));
    now.pages["id1"] = {page_state};  // another window's copy in the same state
    CHECK(!crescent::RowChangedSinceCopy(copied, now));
    for (const std::string& changed : {RowPageState("http://a/b", true, "s", "f", "Name", "E", 0),     // navigated
                                       RowPageState("http://a/", false, "s", "f", "Name", "E", 0),    // unpinned
                                       RowPageState("http://a/", true, "s", "f", "Name", "E", 0, true),  // made a Favorite
                                       RowPageState("http://a/", true, "t", "f", "Name", "E", 0),     // another Space
                                       RowPageState("http://a/", true, "s", "g", "Name", "E", 0),     // another folder
                                       RowPageState("http://a/", true, "s", "f", "New", "E", 0),      // renamed
                                       RowPageState("http://a/", true, "s", "f", "Name", "F", 0),     // another emoji
                                       RowPageState("http://a/", true, "s", "f", "Name", "E", 5)}) {  // put to sleep
      now = copied;
      now.pages["id1"] = {changed};
      CHECK(crescent::RowChangedSinceCopy(copied, now));
    }
    now = copied;
    now.pages["id1"] = {page_state, RowPageState("http://a/", true, "s", "f", "Other", "E", 0)};  // a copy in one window differs
    CHECK(crescent::RowChangedSinceCopy(copied, now));
    now = copied;
    now.pages.erase("id1");  // closed
    CHECK(crescent::RowChangedSinceCopy(copied, now));
    now = copied;
    now.pages["id2"] = {page_state};  // added
    CHECK(crescent::RowChangedSinceCopy(copied, now));
    now = copied;
    now.folders["f"] = "{name:Renamed}";
    CHECK(crescent::RowChangedSinceCopy(copied, now));
    now = copied;
    now.folders["g"] = "{}";
    CHECK(crescent::RowChangedSinceCopy(copied, now));
  }
  {
    using crescent::HeldPage;
    using crescent::HoldersAsTheyWere;
    using crescent::RowPageState;
    using crescent::UntouchedCopies;
    CHECK(RowPageState("http://a/", true, "", "", "", "", 0, true) != RowPageState("http://a/", true, "", "", "", "", 0));  // made a Favorite
    const std::string state = RowPageState("http://a/", true, "s", "f", "Name", "E", 0);
    // A pin that stands between two others and shows a page further on, in two windows.
    const HeldPage first{1, "id", state, "http://a/", "http://a/deep", "p", "q"}, second{2, "id", state, "http://a/", "http://a/", "p", "q"};
    CHECK(HoldersAsTheyWere({first, second}, {second, first}));
    CHECK(HoldersAsTheyWere({first}, {first}));  // (the other window was closed meanwhile: the caller leaves its tab out)
    CHECK(!HoldersAsTheyWere({first, second}, {first}));  // it is there, and is none of them any more
    HeldPage opened_since{3, "id", state, "http://a/", "http://a/", "", ""};  // (in a window opened meanwhile)
    CHECK(HoldersAsTheyWere({first}, {first, opened_since}));
    opened_since.more = "kept";  // and set to Keep Loaded there, or typed into
    CHECK(!HoldersAsTheyWere({first}, {first, opened_since}));
    {
      using crescent::AskAboutTypedText;
      using crescent::LeavesTheLibrary;
      CHECK(LeavesTheLibrary(u"“Home”", u"Work", false, true, u"your Hub") == u"“Work” is only on this computer. “Home” will leave your Hub, your other computers and your phones.");
      CHECK(LeavesTheLibrary(u"“Home”", u"Work", true, true, u"Crescent Cloud") == u"“Work” will only be on this computer. “Home” will leave Crescent Cloud, your other computers and your phones.");
      CHECK(LeavesTheLibrary(u"the Spaces", u"Work", false, true, u"your Hub") == u"“Work” is only on this computer. The Spaces will leave your Hub, your other computers and your phones.");
      CHECK(LeavesTheLibrary(u"the Spaces", u"Work", false, false, u"") == u"Crescent can’t tell right now whether “Work” syncs. If it does not, the Spaces will leave your other computers and your phones.");
      const auto one = AskAboutTypedText(u"Tickets", 1, 1, 1, u"Work");
      CHECK(one.title == u"Move “Tickets” to Work?" && one.text == u"It may have text you typed that isn't sent or saved. The page opens anew in Work, without that text.");
      const auto folder = AskAboutTypedText(u"Recipes", 0, 5, 1, u"Work");
      CHECK(folder.title == u"Move “Recipes” to Work?" && folder.text == u"One of these pages may have text you typed that isn't sent or saved. It opens anew in Work, without that text.");
      const auto tabs = AskAboutTypedText(u"", 4, 4, 3, u"Work");
      CHECK(tabs.title == u"Move 4 tabs to Work?" && tabs.text == u"3 of these pages may have text you typed that isn't sent or saved. They open anew in Work, without that text.");
      // What was agreed to, and what was typed since (a Space's move): a page that was loaded again has none any more, another page or more keys in the same one stop it.
      using crescent::TypedOnlyAsAgreed;
      CHECK(TypedOnlyAsAgreed({}, {}) && TypedOnlyAsAgreed({{3, 5}, {7, 0}}, {{3, 5}}) && TypedOnlyAsAgreed({{3, 5}}, {}));
      CHECK(!TypedOnlyAsAgreed({}, {{3, 1}}) && !TypedOnlyAsAgreed({{3, 5}}, {{3, 6}}) && !TypedOnlyAsAgreed({{3, 5}}, {{3, 5}, {7, 0}}));
    }
    const auto with = [](HeldPage page, int entry, std::string more, bool going) { page.entry = entry; page.more = std::move(more); page.going = going; return page; };
    CHECK(!HoldersAsTheyWere({first}, {with(first, 0, "", true)}));  // somebody pressed a link, and the answer has not come: it still shows the old address
    CHECK(!HoldersAsTheyWere({with(first, 0, "", true)}, {with(first, 0, "", true)}));
    CHECK(!HoldersAsTheyWere({first}, {with(first, 5, "", false)}));      // it went on to the same address
    CHECK(!HoldersAsTheyWere({first}, {with(first, 0, "kept", false)}));  // a tab group, or Keep Loaded
    CHECK(!HoldersAsTheyWere({first}, {first, with(second, 0, "", true)}));
    for (HeldPage changed : {HeldPage{1, "id", state, "http://a/", "http://a/further", "p", "q"},                                              // went on to another page
                             HeldPage{1, "id", state, "http://a/", "http://a/", "p", "q"},                                                    // went back to its own
                             HeldPage{1, "id", state, "http://a/", "http://a/deep", "q", "r"}, HeldPage{1, "id", state, "http://a/", "http://a/deep", "p", ""},  // put elsewhere in its list
                             HeldPage{1, "id", RowPageState("http://a/", true, "s", "f", "Name", "E", 5), "http://a/", "http://a/deep", "p", "q"}}) {
      CHECK(!HoldersAsTheyWere({first, second}, {changed, second}));
      CHECK(!HoldersAsTheyWere({second, first}, {second, changed}));
    }
    // A window opened meanwhile: its copy shows the pin's own address, or somebody has gone on in it already.
    CHECK(HoldersAsTheyWere({first}, {first, {3, "id", state, "http://a/", "http://a/", "", ""}}));
    CHECK(!HoldersAsTheyWere({first}, {first, {3, "id", state, "http://a/", "http://a/other", "p", "q"}}));

    // What was made in the other Profile. `made`: a pin and a Today tab, between their neighbours.
    const HeldPage one{7, "new-1", state, "http://a/", "http://a/", "x", "y"}, other{8, "new-2", RowPageState("http://b/", false, "s", "", "", "", 0), "http://b/", "http://b/", "", "z"};
    const std::set<std::string> both = {"new-1", "new-2"}, only_today = {"new-2"};
    CHECK(UntouchedCopies({one, other}, {other, one}) == both);
    CHECK(UntouchedCopies({one, other}, {other, one, {9, "new-1", state, "http://a/", "http://a/", "", "y"}}) == both);  // the pin's copy in another window of that Profile
    CHECK(UntouchedCopies({one, other}, {other, one, {9, "new-1", state, "http://a/", "http://a/used", "x", "y"}}) == only_today);  // which somebody has used
    CHECK(UntouchedCopies({one, other}, {other, one, {9, "new-1", RowPageState("http://a/", true, "s", "f", "Named", "E", 0), "http://a/", "http://a/", "x", "y"}}) == only_today);
    for (const HeldPage& used : {with(one, 0, "", true), with(one, 5, "", false), with(one, 0, "kept", false)}) CHECK(UntouchedCopies({one, other}, {used, other}) == only_today);
    CHECK(UntouchedCopies({one, other}, {other, one, with({9, "new-1", state, "http://a/", "http://a/", "", "y"}, 0, "", true)}) == only_today);
    CHECK(UntouchedCopies({one, other}, {other, one, with({9, "new-1", state, "http://a/", "http://a/", "", "y"}, 0, "kept", false)}) == only_today);
    CHECK(UntouchedCopies({one, other}, {other}) == only_today);  // it is not there: nothing of it is taken away
    CHECK(UntouchedCopies({one, other}, {}).empty());             // (its window is gone)
    for (const HeldPage& used : {HeldPage{7, "new-1", state, "http://a/", "http://a/used", "x", "y"}, HeldPage{7, "new-1", state, "http://new/", "http://a/", "x", "y"},
                                 HeldPage{7, "new-1", state, "http://a/", "http://a/", "y", "x"}, HeldPage{7, "new-1", RowPageState("http://a/", true, "", "", "Name", "E", 0, true), "http://a/", "http://a/", "x", "y"},
                                 HeldPage{7, "new-1", RowPageState("http://a/", true, "s", "f", "Name", "E", 9), "http://a/", "http://a/", "x", "y"}})
      CHECK(UntouchedCopies({one, other}, {used, other}) == only_today);
  }
  // The command ids: a Space's row and the two fixed items are always kept, and the tab's own Profile is not starved by the others.
  {
    const auto alone = crescent::MoveSpaceIdBudget(10000, 3, 0);
    CHECK_EQ(alone.per_own, size_t{(10000 - 2 - 3) / 3});
    CHECK_EQ(alone.per_other, size_t{0});
    const auto both = crescent::MoveSpaceIdBudget(10000, 1, 4);
    CHECK_EQ(both.per_own, size_t{(10000 - 2 - 5) / 2});
    CHECK(both.per_other * 4 + both.per_own + 5 + 2 <= 10000);
    CHECK(both.per_own >= (10000 - 7) / 2 - 1);
    const auto tiny = crescent::MoveSpaceIdBudget(5, 3, 3);
    CHECK_EQ(tiny.per_own, size_t{0});
    CHECK_EQ(tiny.per_other, size_t{0});
  }
  std::cout << "MOVE_TO_PASS\n";
}

void SnoozePolicy() {
  using crescent::SnoozeState;
  const int64_t now = 1'800'000'000'000;
  CHECK(crescent::SnoozeStateAt(0, now) == SnoozeState::kNone);
  CHECK(crescent::SnoozeStateAt(now + 1, now) == SnoozeState::kAsleep);
  CHECK(crescent::SnoozeStateAt(now, now) == SnoozeState::kDue);
  CHECK(crescent::SnoozeStateAt(now - 5, now) == SnoozeState::kDue);
  CHECK(crescent::IsValidSnoozeUntil(0) && crescent::IsValidSnoozeUntil(now));
  CHECK(!crescent::IsValidSnoozeUntil(-1) && !crescent::IsValidSnoozeUntil(crescent::kMaxStoredSnoozeMs));
  // The label: minutes under an hour (rounded up, never 0m), hours, days; "Due" once it is time.
  const auto chip = [&](int64_t left) { return crescent::SnoozeChipText(now + left, now); };
  CHECK(chip(1) == u"1m");
  CHECK(chip(45 * crescent::kMsPerMinute) == u"45m");
  CHECK(chip(59 * crescent::kMsPerMinute + 30'000) == u"60m" || chip(59 * crescent::kMsPerMinute + 30'000) == u"1h");
  CHECK(chip(60 * crescent::kMsPerMinute) == u"1h");
  CHECK(chip(61 * crescent::kMsPerMinute) == u"1h");
  CHECK(chip(5 * crescent::kMsPerHour + 20 * crescent::kMsPerMinute) == u"5h");
  CHECK(chip(3 * crescent::kMsPerHour - 5000) == u"3h");  // Right after choosing 3 hours.
  CHECK(chip(5 * crescent::kMsPerHour + 40 * crescent::kMsPerMinute) == u"6h");
  CHECK(chip(23 * crescent::kMsPerHour + 20 * crescent::kMsPerMinute) == u"23h");
  CHECK(chip(23 * crescent::kMsPerHour + 59 * crescent::kMsPerMinute) == u"1d");
  CHECK(chip(24 * crescent::kMsPerHour) == u"1d");
  CHECK(chip(2 * crescent::kMsPerDay + 5 * crescent::kMsPerHour) == u"2d");
  CHECK(chip(2 * crescent::kMsPerDay + 13 * crescent::kMsPerHour) == u"3d");
  CHECK(crescent::SnoozeChipText(now, now) == u"Due" && crescent::SnoozeChipText(now - 1000, now) == u"Due");
  CHECK(crescent::SnoozeChipText(0, now).empty());
  // Soonest first, then title, then id.
  std::vector<crescent::SnoozedTab> tabs = {{"c", u"beta", 300}, {"a", u"Zed", 100}, {"b", u"alpha", 300}, {"d", u"alpha", 300}};
  crescent::SortSnoozed(tabs);
  CHECK(tabs[0].id == "a" && tabs[1].id == "b" && tabs[2].id == "d" && tabs[3].id == "c");
  // A custom time: whole amounts from one to a year.
  using crescent::SnoozeUnit;
  CHECK(crescent::CustomSnoozeUntil(now, 2, SnoozeUnit::kHours) == now + 2 * crescent::kMsPerHour);
  CHECK(crescent::CustomSnoozeUntil(now, 90, SnoozeUnit::kMinutes) == now + 90 * crescent::kMsPerMinute);
  CHECK(crescent::CustomSnoozeUntil(now, 3, SnoozeUnit::kDays) == now + 3 * crescent::kMsPerDay);
  CHECK(crescent::CustomSnoozeUntil(now, 2, SnoozeUnit::kWeeks) == now + 14 * crescent::kMsPerDay);
  CHECK(!crescent::CustomSnoozeUntil(now, 0, SnoozeUnit::kHours) && !crescent::CustomSnoozeUntil(now, -3, SnoozeUnit::kHours));
  CHECK(crescent::CustomSnoozeUntil(now, 365, SnoozeUnit::kDays));
  CHECK(!crescent::CustomSnoozeUntil(now, 366, SnoozeUnit::kDays));
  CHECK(!crescent::CustomSnoozeUntil(now, 1'000'000'000'000'000, SnoozeUnit::kWeeks));
  // The menu: +1 h, +3 h, tomorrow 9:00, the Monday after next week's start at 9:00, all local, in order.
  for (const int64_t start : {now, now + 2 * crescent::kMsPerDay, now + 3 * crescent::kMsPerDay,
                              now + 4 * crescent::kMsPerDay, now + 5 * crescent::kMsPerDay,
                              now + 6 * crescent::kMsPerDay, now + 7 * crescent::kMsPerDay}) {
    const auto at = base::Time::FromMillisecondsSinceUnixEpoch(start);
    const auto presets = crescent::SnoozePresets(at);
    CHECK_EQ(presets.size(), size_t{4});
    CHECK_EQ(presets[0].until_ms, start + crescent::kMsPerHour);
    CHECK_EQ(presets[1].until_ms, start + 3 * crescent::kMsPerHour);
    base::Time::Exploded today, tomorrow, week;
    at.LocalExplode(&today);
    base::Time::FromMillisecondsSinceUnixEpoch(presets[2].until_ms).LocalExplode(&tomorrow);
    base::Time::FromMillisecondsSinceUnixEpoch(presets[3].until_ms).LocalExplode(&week);
    CHECK(tomorrow.hour == 9 && tomorrow.minute == 0 && week.hour == 9 && week.minute == 0);
    CHECK_EQ(tomorrow.day_of_week, (today.day_of_week + 1) % 7);
    CHECK_EQ(week.day_of_week, 1);  // Monday
    const int64_t days = (presets[3].until_ms - start) / crescent::kMsPerDay;
    CHECK(days >= 2 && days <= 8);
    CHECK(presets[2].until_ms > presets[1].until_ms - 1 && presets[3].until_ms > presets[2].until_ms);
    CHECK(!presets[0].weekday && !presets[2].weekday && presets[3].weekday);
  }
  CHECK(crescent::SnoozeWeekday(0) == u"Sun" && crescent::SnoozeWeekday(1) == u"Mon" && crescent::SnoozeWeekday(6) == u"Sat" &&
        crescent::SnoozeWeekday(7).empty() && crescent::SnoozeWeekday(-1).empty());
  CHECK(crescent::SnoozeChipName(0) == u"1h" && crescent::SnoozeChipName(3) == u"Next week" && crescent::SnoozeChipName(4).empty());
  std::cout << "SNOOZE_PASS\n";
}


void FolderSortPolicy() {
  using crescent::FolderSort;
  using crescent::SortItem;
  using crescent::SortedItem;
  // The rule ids round-trip, and anything else is not a rule.
  for (const FolderSort sort : crescent::kFolderSorts) CHECK(crescent::ParseFolderSort(crescent::FolderSortId(sort)) == sort);
  CHECK(!crescent::ParseFolderSort("") && !crescent::ParseFolderSort("Name") && !crescent::ParseFolderSort("name_asc "));
  CHECK(crescent::FolderSortLabel(FolderSort::kManual) == u"Manual (my order)");
  // A record's fields: missing, well formed, or not.
  base::DictValue record;
  CHECK(crescent::IsValidFolderSortFields(record) && crescent::ReadFolderSort(record) == FolderSort::kManual &&
        crescent::ReadFoldersFirst(record));
  crescent::WriteFolderSort(record, FolderSort::kRecent);
  crescent::WriteFoldersFirst(record, false);
  CHECK(crescent::IsValidFolderSortFields(record) && crescent::ReadFolderSort(record) == FolderSort::kRecent &&
        !crescent::ReadFoldersFirst(record));
  crescent::WriteFolderSort(record, FolderSort::kManual);
  crescent::WriteFoldersFirst(record, true);
  CHECK(record.empty());  // The defaults are stored as nothing.
  record.Set("sort", "newest_please");
  CHECK(!crescent::IsValidFolderSortFields(record));
  record.Set("sort", 3);
  CHECK(!crescent::IsValidFolderSortFields(record));
  record.Remove("sort");
  record.Set("folders_first", "yes");
  CHECK(!crescent::IsValidFolderSortFields(record));
  // Numbers read as numbers; case is ignored.
  CHECK(crescent::NaturalLess(u"Tab 2", u"Tab 10") && !crescent::NaturalLess(u"Tab 10", u"Tab 2"));
  CHECK(crescent::NaturalLess(u"alpha", u"Beta") && crescent::NaturalLess(u"a", u"ab"));
  CHECK(!crescent::NaturalLess(u"same", u"SAME") && !crescent::NaturalLess(u"SAME", u"same"));
  CHECK(crescent::NaturalLess(u"v007", u"v8") && crescent::NaturalLess(u"x", u"x1"));
  // A folder's list in manual order: a subfolder (Zoo), then four tabs; Beta is the newest and was opened last.
  const std::vector<SortItem> items = {
      {true, 0, u"Zoo", "", 500, 0},
      {false, 0, u"beta", "b.example", 400, 30},
      {false, 1, u"Alpha 10", "a.example", 100, 10},
      {false, 2, u"Alpha 2", "", 0, 0},
      {false, 3, u"Gamma", "a.example", 300, 20}};
  const auto ids = [](const std::vector<SortedItem>& sorted) {
    std::string out;
    for (const auto& item : sorted) out += (item.folder ? "F" : "T") + std::to_string(item.index) + " ";
    return out;
  };
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kManual, true)), std::string("F0 T0 T1 T2 T3 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kManual, false)), std::string("F0 T0 T1 T2 T3 "));
  // Name: the subfolder stays on top; the tabs by name, numbers as numbers.
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kNameAsc, true)), std::string("F0 T2 T1 T0 T3 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kNameDesc, true)), std::string("F0 T3 T0 T1 T2 "));
  // Without "Folders Above Tabs", the subfolder is sorted in by its name (Zoo last A to Z, first Z to A).
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kNameAsc, false)), std::string("T2 T1 T0 T3 F0 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kNameDesc, false)), std::string("F0 T3 T0 T1 T2 "));
  // Website: by site, then name; a tab without one goes last. Subfolders can't mix: they stay on top.
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kSite, true)), std::string("F0 T1 T3 T0 T2 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kSite, false)), std::string("F0 T1 T3 T0 T2 "));
  CHECK(crescent::FoldersCanMix(FolderSort::kRecent) && !crescent::FoldersCanMix(FolderSort::kSite) &&
        !crescent::FoldersCanMix(FolderSort::kNewest) && !crescent::FoldersCanMix(FolderSort::kManual));
  // Recently opened: newest first, never opened last; a subfolder mixes in by its newest tab when asked.
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kRecent, true)), std::string("F0 T0 T3 T1 T2 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kRecent, false)), std::string("F0 T0 T3 T1 T2 "));
  // Added: dated first, newest or oldest first; the undated keep their manual order after them.
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kNewest, true)), std::string("F0 T0 T3 T1 T2 "));
  CHECK_EQ(ids(crescent::SortFolderItems(items, FolderSort::kOldest, true)), std::string("F0 T1 T3 T0 T2 "));
  // Equal keys keep the manual order.
  const std::vector<SortItem> ties = {{false, 0, u"x", "", 0, 5}, {false, 1, u"X", "", 0, 5}, {false, 2, u"x", "", 0, 5}};
  CHECK_EQ(ids(crescent::SortFolderItems(ties, FolderSort::kNameAsc, true)), std::string("T0 T1 T2 "));
  CHECK_EQ(ids(crescent::SortFolderItems(ties, FolderSort::kNewest, true)), std::string("T0 T1 T2 "));
  CHECK(crescent::SortFolderItems({}, FolderSort::kNameAsc, true).empty());
  // Dragging within a folder is for Manual only.
  CHECK(crescent::CanReorderWithin(FolderSort::kManual) && !crescent::CanReorderWithin(FolderSort::kRecent));
  std::cout << "FOLDER_SORT_PASS\n";
}

// A parsed XML element as the data decoder gives it, with optional text and attributes.
base::Value Xml(const std::string& tag, base::ListValue children = {}, const std::string& text = "", base::DictValue attributes = {}) {
  if (!text.empty()) children.Append(base::DictValue().Set("type", "text").Set("text", text));
  base::DictValue element;
  element.Set("type", "element");
  element.Set("tag", tag);
  if (!attributes.empty()) element.Set("attributes", std::move(attributes));
  element.Set("children", std::move(children));
  return base::Value(std::move(element));
}
template <typename... Elements>
base::ListValue Children(Elements... elements) {
  base::ListValue list;
  (list.Append(std::move(elements)), ...);
  return list;
}

void LiveFeeds() {
  auto item = [](const std::string& title, const std::string& link) {
    return Xml("item", Children(Xml("title", {}, title), Xml("link", {}, link)));
  };
  auto feed = crescent::ReadFeed(
      Xml("rss", Children(Xml("channel", Children(Xml("title", {}, "News"), item("One", "https://example.com/1"),
                                                  item("Script", "javascript:alert(1)"), item("Login", "https://a:b@example.com/"),
                                                  item("Two", "http://example.com/2"))))),
      25);
  CHECK(feed && feed->title == "News" && feed->items.size() == 2 && feed->items[0].title == "One" &&
        feed->items[1].url == "http://example.com/2");
  auto entry = [](const std::string& rel, const std::string& href) {
    base::DictValue attributes;
    attributes.Set("href", href);
    if (!rel.empty()) attributes.Set("rel", rel);
    return Xml("entry", Children(Xml("title", {}, "E"), Xml("link", {}, "", std::move(attributes))));
  };
  feed = crescent::ReadFeed(Xml("feed", Children(Xml("title", {}, "Atom"), entry("alternate", "https://example.com/a"),
                                                 entry("self", "https://example.com/self"))),
                            25);
  CHECK(feed && feed->title == "Atom" && feed->items.size() == 1 && feed->items[0].url == "https://example.com/a");
  // A feed with nothing in it is a feed (its folder empties); anything else that parses is not (its folder is kept).
  feed = crescent::ReadFeed(Xml("rss", Children(Xml("channel", Children(Xml("title", {}, "Quiet"))))), 25);
  CHECK(feed && feed->title == "Quiet" && feed->items.empty());
  CHECK(crescent::ReadFeed(Xml("feed"), 25) && crescent::ReadFeed(Xml("feed"), 25)->items.empty());
  CHECK(!crescent::ReadFeed(Xml("rss"), 25));
  CHECK(!crescent::ReadFeed(Xml("rss", Children(Xml("error", {}, "unavailable"))), 25));
  CHECK(!crescent::ReadFeed(Xml("error", Children(Xml("message", {}, "Service unavailable"))), 25));
  CHECK(!crescent::ReadFeed(Xml("html", Children(Xml("body"))), 25));
  CHECK(!crescent::ReadFeed(Xml("rdf:RDF", Children(Xml("channel"))), 25));
  CHECK(!crescent::ReadFeed(base::Value("text"), 25));
  // At most the limit, in the feed's order.
  feed = crescent::ReadFeed(Xml("rss", Children(Xml("channel", Children(item("1", "https://example.com/1"), item("2", "https://example.com/2"),
                                                                        item("3", "https://example.com/3"))))),
                            2);
  CHECK(feed && feed->items.size() == 2 && feed->items[1].title == "2");
  std::cout << "LIVE_FEED_PASS\n";
}

void SyncStatusPolicy() {
  using namespace crescent;
  auto facts = [](SyncStatusPhase phase, auto&&... set) {
    SyncStatusFacts f;
    f.phase = phase;
    f.profile_linked = true;
    (set(f), ...);
    return f;
  };
  const auto none = [](SyncStatusFacts&) {};
  // Sync that was never set up on this Mac shows nothing; a paused connection shows even with no phase. The Mac that is the Hub shows the Hub indicator, never a sync status, whatever its own sync phase
  // says (hub_chip_smoke has the whole table).
  CHECK(SyncStatusOf(SyncStatusFacts{}).kind == SyncStatusKind::kHidden && SyncStatusOf(SyncStatusFacts{}).word.empty());
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kOff, none)).kind == SyncStatusKind::kHidden);
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kOff, [](SyncStatusFacts& f) { f.hub_mac = true; f.hub_service = HubService::kOn; f.hub_devices = 3; })).word == u"Hub · 3 devices");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.hub_service = HubService::kOn; })).kind == SyncStatusKind::kHub);
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kOff, [](SyncStatusFacts& f) { f.paused = true; })).word == u"Paused");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.paused = true; })).kind == SyncStatusKind::kPaused);
  // A joined Mac: the words follow MacSync's phase.
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, none)).word == u"Synced");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kSyncing, none)).word == u"Syncing" && SyncStatusOf(facts(SyncStatusPhase::kLinking, none)).word == u"Syncing");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kWaiting, none)).word == u"Syncing");
  // "Your Hub isn't answering" (Settings > Account) is Offline, in either form the Hub's silence takes.
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kHubSilent, none)).word == u"Offline");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kHubSilent, none)).sentence.find(u"isn't answering") != std::u16string::npos);
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.hub_silent = true; })).kind == SyncStatusKind::kOffline);
  // Up to date is not claimed while changes wait or something from the Hub does not fit.
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.unsent = 3; })).kind == SyncStatusKind::kSyncing);
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.unplaced = true; })).kind == SyncStatusKind::kPartial);
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kError, none)).word == u"Error" && SyncStatusOf(facts(SyncStatusPhase::kUpdateHub, none)).word == u"Error");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kChoose, none)).word == u"Set up" && SyncStatusOf(facts(SyncStatusPhase::kNeedsWindow, none)).word == u"Waiting");
  // A Profile that is not part of the connection, and a Mac the Hub removed, are not syncing.
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kUpToDate, [](SyncStatusFacts& f) { f.profile_linked = false; })).word == u"Not syncing");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kError, [](SyncStatusFacts& f) { f.removed = true; })).word == u"Not syncing");
  // The required setup choice says "Set up" whether or not the Profile is linked yet (the joining Profile is not): never "Not syncing".
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kChoose, [](SyncStatusFacts& f) { f.profile_linked = false; })).word == u"Set up");
  CHECK(SyncStatusOf(facts(SyncStatusPhase::kChoose, [](SyncStatusFacts& f) { f.profile_linked = false; })).kind == SyncStatusKind::kSetUp);
  // Every shown state has a short word (at most a dozen characters) and a longer sentence for the tooltip.
  for (SyncStatusPhase phase : {SyncStatusPhase::kWaiting, SyncStatusPhase::kUpdateHub, SyncStatusPhase::kChoose, SyncStatusPhase::kLinking, SyncStatusPhase::kSyncing,
                                SyncStatusPhase::kUpToDate, SyncStatusPhase::kHubSilent, SyncStatusPhase::kNeedsWindow, SyncStatusPhase::kError}) {
    const SyncStatus status = SyncStatusOf(facts(phase, none));
    CHECK(status.kind != SyncStatusKind::kHidden && !status.word.empty() && status.word.size() <= 12 && status.sentence.size() > status.word.size());
  }
  // On Crescent Cloud no sentence speaks of a Hub.
  for (SyncStatusPhase phase : {SyncStatusPhase::kWaiting, SyncStatusPhase::kUpdateHub, SyncStatusPhase::kChoose, SyncStatusPhase::kLinking, SyncStatusPhase::kSyncing,
                                SyncStatusPhase::kUpToDate, SyncStatusPhase::kHubSilent, SyncStatusPhase::kNeedsWindow, SyncStatusPhase::kError}) {
    for (const bool linked : {true, false}) {
      SyncStatusFacts cloud = facts(phase, none);
      cloud.cloud = true;
      cloud.profile_linked = linked;
      CHECK(SyncStatusOf(cloud).sentence.find(u"Hub") == std::u16string::npos);
    }
  }
  // A library that moved to a computer this Mac cannot reach: its sentence, as it is, whatever the old place does; a Profile that is not synced still says so.
  for (SyncStatusPhase phase : {SyncStatusPhase::kSyncing, SyncStatusPhase::kUpToDate, SyncStatusPhase::kHubSilent, SyncStatusPhase::kError}) {
    SyncStatusFacts moved = facts(phase, none);
    moved.cloud = true;
    moved.moved_waiting = u"Your library moved to your Hub.";
    CHECK(SyncStatusOf(moved).word == u"Offline" && SyncStatusOf(moved).kind == SyncStatusKind::kOffline && SyncStatusOf(moved).sentence == moved.moved_waiting);
    moved.profile_linked = false;
    CHECK(SyncStatusOf(moved).word == u"Not syncing");
  }
  std::cout << "SYNC_STATUS_PASS\n";
}

// The Hub's "devices" answer as the Hub indicator reads it (crescent/hub_presence_read.h): the shape DesktopHub::Call("devices") makes (keys in the canonical order, "seen" a millisecond clock beyond 32 bits).
// What is done with it (how many count as connected) is in hub_chip_smoke.
void HubPresenceRead() {
  using namespace crescent::hub_presence;
  const auto answer = ReadDevices(R"({"devices":[{"acked":12,"device":"hub","role":"member","seen":1800000000123},{"acked":12,"device":"phone","role":"member","seen":1800000010000},)"
                                  R"({"acked":0,"device":"kit","role":"recovery","seen":0}],"head":12,"ok":true,"self":"hub"})");
  CHECK(answer && answer->self == "hub" && answer->devices.size() == 3);
  CHECK(answer->devices[0].id == "hub" && answer->devices[0].seen_ms == 1800000000123);
  CHECK(answer->devices[1].id == "phone" && answer->devices[1].role == "member" && answer->devices[1].seen_ms == 1800000010000);
  CHECK(answer->devices[2].role == "recovery" && answer->devices[2].seen_ms == 0);
  // The Hub's own device and the Recovery Kit's key are no one's connection; the phone is, for half a minute after its last call.
  CHECK(ConnectedNow(*answer, 1800000020000) == 1);
  CHECK(ConnectedNow(*answer, 1800000040000) == 1);
  CHECK(ConnectedNow(*answer, 1800000040001) == 0);
  const auto empty = ReadDevices(R"({"devices":[],"head":0,"ok":true,"self":"hub"})");
  CHECK(empty && empty->devices.empty() && ConnectedNow(*empty, 1800000000000) == 0);
  // What is not an answer is not read as "no devices": the caller keeps the number it had.
  for (const char* other : {"", "[]", "{}", R"({"ok":false,"error":"NOT_READY"})", R"({"error":"NOT_RUNNING","ok":false})", R"({"ok":true,"self":"hub"})", R"({"ok":true,"devices":[]})",
                            R"({"ok":true,"self":"hub","devices":[{"device":"a","role":"member"}]})", R"({"ok":true,"self":"hub","devices":[7]})"}) {
    CHECK(!ReadDevices(other));
  }
  std::cout << "HUB_PRESENCE_READ_PASS\n";
}

// A Profile with no Space has no icon in the bottom row; a draft is never a destination and a draft with no panel is an orphan (crescent/space_create_policy.h).
void ProfileRowAndDraftPolicy() {
  using namespace crescent;
  // The row: a Profile with no Space of its own (its last Space was deleted: "Not used") has NO icon, not a placeholder one at the end.
  CHECK(!ProfileHasRowIcon({.known = true, .real_spaces = 0}));
  CHECK(ProfileHasRowIcon({.known = true, .real_spaces = 1}));
  CHECK(ProfileHasRowIcon({.known = true, .real_spaces = 4}));
  // A Profile whose last Space was deleted on purpose has no icon, readable registry or not; one that has a Space again (the flag is cleared) or is only unreadable keeps it.
  CHECK(!ProfileHasRowIcon({.known = true, .real_spaces = 0, .spaces_removed = true}));
  CHECK(!ProfileHasRowIcon({.known = false, .real_spaces = 0, .spaces_removed = true}));
  CHECK(ProfileHasRowIcon({.known = true, .real_spaces = 2, .spaces_removed = true}));
  CHECK(ProfileHasRowIcon({.known = false, .real_spaces = 0, .spaces_removed = false}));
  {
    // `{}` is the VALID empty registry (what the last Space's deletion leaves): known, none, no icon; damaged data is not valid, so it stays unknown and keeps its icon.
    const base::DictValue empty;
    CHECK(IsValidWorkspaceRegistry(empty) && RealSpaceCount(empty) == 0u);
    CHECK(!ProfileHasRowIcon({.known = IsValidWorkspaceRegistry(empty), .real_spaces = RealSpaceCount(empty)}));
    base::DictValue damaged;
    damaged.Set("version", 999);
    CHECK(!IsValidWorkspaceRegistry(damaged));
    CHECK(ProfileHasRowIcon({.known = IsValidWorkspaceRegistry(damaged), .real_spaces = 0}));
  }
  CHECK(ProfileHasRowIcon({.known = false, .real_spaces = 0}));  // not read (an unreadable registry): it may have Spaces, so its one icon stays
  {
    // Three Profiles; the second has no Space: its icon is gone from the row, wherever the saved order put it, and the row has no gap or placeholder.
    const std::vector<std::pair<std::string, ProfileRowFacts>> all = {{"Default", {true, 2}}, {"Profile 1", {true, 0}}, {"Profile 2", {true, 1}}};
    std::vector<SpaceRowProfile> shown;
    for (const auto& [name, facts] : all) {
      if (!ProfileHasRowIcon(facts)) continue;
      SpaceRowProfile profile;
      profile.profile = name;
      for (size_t i = 0; i < facts.real_spaces; ++i) profile.spaces.push_back(name + "-s" + std::to_string(i));
      shown.push_back(std::move(profile));
    }
    for (const auto& saved : {std::vector<std::string>{}, std::vector<std::string>{"Profile 1", "Profile 2/Profile 2-s0", "Default/Default-s0"},
                              std::vector<std::string>{"Profile 2/Profile 2-s0", "Profile 1"}}) {
      const auto row = BuildSpaceRow(shown, saved);
      CHECK_EQ(row.size(), 3u);
      for (const auto& item : row) CHECK(item.profile != "Profile 1" && !item.space.empty());
    }
    // The Profile gets a Space again (the person made one for it): its icon is back.
    CHECK(ProfileHasRowIcon({true, 1}));
  }
  // Registries.
  base::DictValue registry;
  CHECK(InitializeWorkspaceRegistry(registry));
  const std::string home = *(*registry.FindList("spaces"))[0].GetDict().FindString("id");
  CHECK_EQ(RealSpaceCount(registry), 1u);
  CHECK_EQ(RealSpaceCount(base::DictValue()), 0u);  // a Profile with no registry has no Spaces: "Not used"
  const auto first_draft = CreateSpace(registry, u"New Space");
  const auto second_draft = CreateSpace(registry, u"New Space");
  CHECK(first_draft && second_draft);
  for (auto& value : *registry.FindList("spaces"))
    if (*value.GetDict().FindString("id") != home) value.GetDict().Set(kSpaceDraftKey, true);
  CHECK_EQ(RealSpaceCount(registry), 1u);  // drafts are no Space of the Profile
  CHECK(IsDraftSpaceId(registry, *first_draft) && IsDraftSpaceId(registry, *second_draft) && !IsDraftSpaceId(registry, home));
  CHECK(!IsDraftSpaceId(registry, "nothing") && !IsDraftSpaceId(base::DictValue(), home));
  // Where a window goes from a Space that is removed: the first REAL Space, never a draft (the registry's own MainSpaceExcept would take a draft here).
  CHECK_EQ(MainRealSpaceExcept(registry, *first_draft), home);
  CHECK_EQ(MainRealSpaceExcept(registry, home), "");  // only drafts are left: nowhere real to go
  CHECK_EQ(MainSpaceExcept(registry, home), "");  // the registry's own rule is the same: it never picks a draft either (phone sync's deletion uses it)
  CHECK_EQ(MainRealSpaceExcept(base::DictValue(), home), "");
  // A draft listed before the real Space (a reordered registry) is skipped too.
  {
    auto reordered = registry.Clone();
    auto* spaces = reordered.FindList("spaces");
    base::Value moved = std::move(spaces->front());  // [home, draft, draft] -> [draft, draft, home]
    spaces->erase(spaces->begin());
    spaces->Append(std::move(moved));
    CHECK_EQ(MainSpaceExcept(reordered, "other"), home);
    CHECK_EQ(MainRealSpaceExcept(reordered, "other"), home);
  }
  // A destination asked for: that Space when it is real, otherwise the first real Space; never a draft, never a missing id; none without a real Space.
  CHECK_EQ(RealDestination(registry, home), home);
  CHECK_EQ(RealDestination(registry, *first_draft), home);
  CHECK_EQ(RealDestination(registry, "gone"), home);
  CHECK_EQ(RealDestination(registry, ""), home);
  {
    auto only_drafts = registry.Clone();
    only_drafts.FindList("spaces")->erase(only_drafts.FindList("spaces")->begin());
    CHECK_EQ(RealDestination(only_drafts, *first_draft), "");
  }
  // Orphans: a draft that no panel holds; the drafts of panels that are open stay; a registry with no draft has none; a missing or invalid registry has none.
  CHECK(OrphanDraftSpaces(registry, {}) == (std::vector<std::string>{*first_draft, *second_draft}));
  CHECK(OrphanDraftSpaces(registry, {*first_draft}) == (std::vector<std::string>{*second_draft}));
  CHECK(OrphanDraftSpaces(registry, {*first_draft, *second_draft}).empty());
  CHECK(OrphanDraftSpaces(registry, {home, std::string("other")}).size() == 2u);  // an open panel for a Space that is not a draft protects nothing
  {
    base::DictValue clean;
    CHECK(InitializeWorkspaceRegistry(clean));
    CHECK(OrphanDraftSpaces(clean, {}).empty());
    CHECK(OrphanDraftSpaces(base::DictValue(), {}).empty());
    base::DictValue invalid;
    invalid.Set("version", 99);
    CHECK(OrphanDraftSpaces(invalid, {}).empty());
  }
  // Every chooser leaves drafts out: Export into Folder, the delete destination (whoever supplied it), sync's destination.
  CHECK(ExportDestinations(registry, home).empty());  // only drafts besides it
  {
    auto two_real = registry.Clone();
    const auto work = CreateSpace(two_real, u"Work");
    CHECK(work);
    CHECK(ExportDestinations(two_real, home) == (std::vector<std::string>{*work}));
    CHECK(ExportDestinations(two_real, *work) == (std::vector<std::string>{home}));
    CHECK(ExportDestinations(two_real, "gone") == (std::vector<std::string>{home, *work}));
    CHECK(ExportDestinations(base::DictValue(), home).empty());
    // The pages of a deleted Space: a supplied real Space is kept; a draft, the Space itself, a missing id or none fall back to the first real Space.
    CHECK_EQ(DeleteDestination(two_real, home, *work), *work);
    CHECK_EQ(DeleteDestination(two_real, home, *first_draft), *work);
    CHECK_EQ(DeleteDestination(two_real, *work, *first_draft), home);
    CHECK_EQ(DeleteDestination(two_real, home, home), *work);
    CHECK_EQ(DeleteDestination(two_real, home, "gone"), *work);
    CHECK_EQ(DeleteDestination(two_real, home, ""), *work);
    CHECK_EQ(DeleteDestination(registry, home, *first_draft), "");  // nothing real can receive them
  }
  // Recovery: a draft that is the Profile's only record and that no panel holds becomes a real Space (it cannot be removed); anything else is left alone.
  {
    base::DictValue sole;
    CHECK(InitializeWorkspaceRegistry(sole));
    const auto draft = CreateSpace(sole, u"New Space");
    CHECK(draft);
    sole.FindList("spaces")->erase(sole.FindList("spaces")->begin());  // [draft]
    sole.FindList("spaces")->front().GetDict().Set(kSpaceDraftKey, true);
    auto held = sole.Clone();
    CHECK(!PromoteSoleOrphanDraft(held, {*draft}) && held == sole);  // its panel is open: leave it
    CHECK(PromoteSoleOrphanDraft(sole, {}));
    CHECK(!IsDraftSpaceId(sole, *draft) && RealSpaceCount(sole) == 1u);
    CHECK_EQ(*sole.FindList("spaces")->front().GetDict().FindString("name"), "Home");
    CHECK(!PromoteSoleOrphanDraft(sole, {}));  // not a draft any more
    CHECK(!PromoteSoleOrphanDraft(registry, {}));  // more than one record: the sweep removes the drafts instead
    base::DictValue none;
    CHECK(!PromoteSoleOrphanDraft(none, {}));
    base::DictValue named;
    CHECK(InitializeWorkspaceRegistry(named));
    named.FindList("spaces")->front().GetDict().Set("name", "Reading");
    named.FindList("spaces")->front().GetDict().Set(kSpaceDraftKey, true);
    CHECK(PromoteSoleOrphanDraft(named, {}) && *named.FindList("spaces")->front().GetDict().FindString("name") == "Reading");
  }
  {
    // A Space moved to another Profile while a Create a Space panel is open in another window (a draft in the source): the real Space can leave (allow_last), but what is left must
    // hold a REAL Space, so a new "Home" stands after the draft and no window is ever sent into the draft.
    base::DictValue only_real;
    CHECK(InitializeWorkspaceRegistry(only_real));
    const std::string real = *only_real.FindList("spaces")->front().GetDict().FindString("id");
    const auto draft = CreateSpace(only_real, u"New Space");
    CHECK(draft);
    for (auto& value : *only_real.FindList("spaces"))
      if (*value.GetDict().FindString("id") == *draft) value.GetDict().Set(kSpaceDraftKey, true);
    base::DictValue folders;
    auto refused = only_real.Clone();
    auto refused_folders = folders.Clone();
    CHECK(!RemoveSpace(refused, refused_folders, real));  // without allow_last the rule is as before
    CHECK(refused == only_real);
    auto moved = only_real.Clone();
    CHECK(RemoveSpace(moved, folders, real, /*allow_last=*/true));
    CHECK(IsValidWorkspaceRegistry(moved) && HasSpaceID(moved, *draft) && !HasSpaceID(moved, real));
    CHECK_EQ(RealSpaceCount(moved), 1u);                  // a new real Space (Home) was made
    CHECK(IsDraftSpaceId(moved, *draft));                  // the draft is kept for its panel
    const std::string first = MainSpaceExcept(moved, "");  // where the window that showed the moved Space goes
    CHECK(!first.empty() && first != *draft && !IsDraftSpaceId(moved, first));
    CHECK_EQ(RealDestination(moved, *draft), first);
    // With no draft the last Space is still replaced by a new Home, and several drafts change nothing.
    base::DictValue alone;
    CHECK(InitializeWorkspaceRegistry(alone));
    const std::string alone_id = *alone.FindList("spaces")->front().GetDict().FindString("id");
    CHECK(RemoveSpace(alone, folders, alone_id, /*allow_last=*/true) && RealSpaceCount(alone) == 1u && !HasSpaceID(alone, alone_id));
    auto two_drafts = only_real.Clone();
    const auto other = CreateSpace(two_drafts, u"New Space");
    CHECK(other);
    for (auto& value : *two_drafts.FindList("spaces"))
      if (*value.GetDict().FindString("id") == *other) value.GetDict().Set(kSpaceDraftKey, true);
    CHECK(RemoveSpace(two_drafts, folders, real, /*allow_last=*/true));
    CHECK_EQ(RealSpaceCount(two_drafts), 1u);
    CHECK_EQ(two_drafts.FindList("spaces")->size(), 3u);
  }
  {
    // The row of a loaded Profile lists its Spaces whether or not its (valid) registry can be written: two Spaces, two icons, and a draft none. A missing or invalid registry lists none.
    base::DictValue listed;
    CHECK(InitializeWorkspaceRegistry(listed));
    const auto work = CreateSpace(listed, u"Work");
    CHECK(work);
    const auto draft = CreateSpace(listed, u"New Space");
    CHECK(draft);
    for (auto& value : *listed.FindList("spaces"))
      if (*value.GetDict().FindString("id") == *draft) value.GetDict().Set(kSpaceDraftKey, true);
    const base::Value value(listed.Clone());
    const auto ids = RowSpaceIds(&value);
    CHECK_EQ(ids.size(), 2u);
    CHECK(ids[1] == *work && ids[0] != *draft && ids[1] != *draft);
    CHECK(RowSpaceIds(nullptr).empty());
    const base::Value empty{base::DictValue()};
    CHECK(RowSpaceIds(&empty).empty());
    base::DictValue damaged;
    damaged.Set("version", 999);
    const base::Value damaged_value(std::move(damaged));
    CHECK(RowSpaceIds(&damaged_value).empty());
    const base::Value not_dict(3);
    CHECK(RowSpaceIds(&not_dict).empty());
  }
  {
    // The shared count of a Profile that is not loaded follows its file: the first reading fills only what is unknown; any later reading that differs (N to 0 too) replaces it.
    using Count = std::optional<size_t>;
    CHECK(SharedSpaceCountAfterRead(std::nullopt, std::nullopt, Count(2)) == Count(2));    // unknown: the file tells
    CHECK(SharedSpaceCountAfterRead(Count(3), std::nullopt, Count(2)) == Count(3));        // first reading: the held (newer) count stays
    CHECK(SharedSpaceCountAfterRead(Count(3), Count(2), Count(2)) == Count(3));            // the file did not change
    CHECK(SharedSpaceCountAfterRead(Count(3), Count(3), Count(5)) == Count(5));            // the file changed: its count
    CHECK(SharedSpaceCountAfterRead(Count(2), Count(2), Count(0)) == Count(0));            // N to 0 is a change like any other
    CHECK(SharedSpaceCountAfterRead(Count(0), Count(0), Count(1)) == Count(1));            // and 0 to N
    CHECK(SharedSpaceCountAfterRead(Count(2), Count(2), std::nullopt) == Count(2));        // an unreadable file changes nothing
    CHECK(SharedSpaceCountAfterRead(std::nullopt, std::nullopt, std::nullopt) == std::nullopt);
  }
  std::cout << "PROFILE_ROW_DRAFT_PASS\n";
}

void SpaceCreatePolicy() {
  using namespace crescent;
  // A draft is no icon of the bottom row, so none is selected while the panel is open.
  CHECK(SpaceListedInRow(false));
  CHECK(!SpaceListedInRow(true));
  // The panel leaves when the window shows another Space (an icon, a key), never while Create or Cancel is under way.
  CHECK(!CreatePanelLeaves("draft1", "draft1", false));
  CHECK(CreatePanelLeaves("draft1", "home", false));
  CHECK(!CreatePanelLeaves("draft1", "home", true));
  CHECK(CreatePanelExitFor(true) == CreatePanelExit::kBackToPrevious);
  CHECK(CreatePanelExitFor(false) == CreatePanelExit::kStayWhereChosen);
  // Create Space acts only on a name the registry would keep: empty and white-space names leave it disabled, and Return follows it.
  CHECK(!CreateSpaceEnabled(u"") && !CreateSpaceEnabled(u"   ") && !CreateSpaceEnabled(u"\t \n"));
  CHECK(CreateSpaceEnabled(u"Work") && CreateSpaceEnabled(u"  Work  ") && CreateSpaceEnabled(u"日本語") && CreateSpaceEnabled(u"a"));
  CHECK(!CreateSpaceEnabled(std::u16string(300, u'x')));  // longer than a Space name may be (the registry's own limit)
  CHECK(!CreateSpaceEnabled(std::u16string(u"a\x01b")));  // a control character
  // The button's fill is the draft Space's accent, opaque; a theme with almost no hue (monochrome) falls back to Crescent's own accent.
  CHECK_EQ(CreateButtonFill(0xFF5200FFu, 0xFF8B6CFFu), 0xFF5200FFu);
  CHECK_EQ(CreateButtonFill(0x805200FFu, 0xFF8B6CFFu), 0xFF5200FFu);  // opaque whatever the alpha it came with
  CHECK_EQ(CreateButtonFill(0xFF808080u, 0xFF8B6CFFu), 0xFF8B6CFFu);
  CHECK_EQ(CreateButtonFill(0xFF6B7A5Au, 0xFF8B6CFFu), 0xFF8B6CFFu);   // a grey-olive accent reads as disabled
  CHECK_EQ(CreateButtonFill(0x005200FFu, 0xFF8B6CFFu), 0xFF8B6CFFu);   // no accent at all
  // Escape: the panel and Crescent's blank page leave; a text field that is not the panel's and a site's page keep their own Escape; a
  // menu open or a key held down never leaves.
  using F = EscapeFocus;
  for (F focus : {F::kPanel, F::kBlankPage, F::kElsewhere}) {
    CHECK(EscapeLeavesCreatePanel(focus, /*menu_open=*/false, /*repeat=*/false));
    CHECK(!EscapeLeavesCreatePanel(focus, /*menu_open=*/true, false));
    CHECK(!EscapeLeavesCreatePanel(focus, false, /*repeat=*/true));
  }
  for (F focus : {F::kOtherTextField, F::kOtherPage}) CHECK(!EscapeLeavesCreatePanel(focus, false, false));
  // The theme editor stays inside the window: 440..1298 in a window 60..960 moves up to start at 102; one that fits stays; one taller than the window starts at its top.
  CHECK_EQ(ClampPopoverTop(440, 858, 60, 960), 102);
  CHECK_EQ(ClampPopoverTop(200, 500, 60, 960), 200);
  CHECK_EQ(ClampPopoverTop(460, 500, 60, 960), 460);
  CHECK_EQ(ClampPopoverTop(500, 1200, 60, 960), 60);
  CHECK_EQ(ClampPopoverTop(10, 300, 60, 960), 60);  // above the window: down to its top
  CHECK_EQ(ClampPopoverLeft(900, 300, 0, 1000), 700);  // across: moved in as far as it must
  CHECK_EQ(ClampPopoverLeft(100, 300, 0, 1000), 100);
  CHECK_EQ(ClampPopoverLeft(-50, 300, 0, 1000), 0);
  std::cout << "SPACE_CREATE_PASS\n";
}

void SpaceDeletePolicy() {
  using namespace crescent;
  // No pins of any kind: deleted at once, with no dialog.
  CHECK(!SpaceHasPins({}));
  CHECK(!AskBeforeDeleting({}).dialog);
  CHECK(AskBeforeDeleting({.pinned_tabs = 1}).dialog);
  CHECK(AskBeforeDeleting({.folders_with_pins = 2}).dialog);
  CHECK(AskBeforeDeleting({.tabless_pins = 1}).dialog);
  CHECK(AskBeforeDeleting({.pinned_tabs = 1}).mode == DeleteMode::kArchive);  // the default is the Archive
  // The last Space cannot go; a draft being made does not count as a Space.
  CHECK(!CanDeleteSpace(0) && !CanDeleteSpace(1) && CanDeleteSpace(2));
  // The popup lists the other Spaces of the Profile in order, without the deleted one or a draft.
  const std::vector<MoveSpaceOption> spaces = {{"a", false}, {"b", false}, {"c", true}, {"d", false}};
  CHECK((MoveTargets(spaces, "b") == std::vector<std::string>{"a", "d"}));
  CHECK((MoveTargets(spaces, "a") == std::vector<std::string>{"b", "d"}));
  CHECK(DefaultMoveTarget(spaces, "a") == std::optional<std::string>("b"));
  CHECK(!DefaultMoveTarget({{"a", false}}, "a"));
  // Archive stays the default; Move needs a target that is still there. One that has gone is NOT replaced by the Archive: nothing is done, and the caller says so.
  CHECK(ConfirmedDeletion(DeleteMode::kArchive, "d", spaces, "b").mode == DeleteMode::kArchive);
  CHECK(!ConfirmedDeletion(DeleteMode::kArchive, "gone", spaces, "b").target_gone);  // (the Archive was chosen: the target is not asked)
  const DeleteAsk moved = ConfirmedDeletion(DeleteMode::kMove, "d", spaces, "b");
  CHECK(moved.mode == DeleteMode::kMove && moved.move_to == "d" && !moved.target_gone);
  for (const char* gone : {"b" /* itself */, "c" /* a draft */, "gone", ""}) {
    const DeleteAsk ask = ConfirmedDeletion(DeleteMode::kMove, gone, spaces, "b");
    CHECK(ask.target_gone && ask.mode == DeleteMode::kArchive && ask.move_to.empty());
  }
  // A, B, C: Move A to B is chosen; B is deleted elsewhere before the dialog is confirmed: A is kept, never archived in B's place.
  {
    const std::vector<MoveSpaceOption> after = {{"a", false}, {"c", false}};
    CHECK(ConfirmedDeletion(DeleteMode::kMove, "b", after, "a").target_gone);
    CHECK(!ConfirmedDeletion(DeleteMode::kMove, "c", after, "a").target_gone);
  }
  CHECK(DeleteSpaceTitle(u"abc") == u"Delete your \u201cabc\u201d Space?");
  CHECK(DeleteSpaceLine(DeleteMode::kArchive).find(u"archive") != std::u16string::npos);
  CHECK(DeleteSpaceLine(DeleteMode::kMove).find(u"move") != std::u16string::npos);
  // The line follows the choice and names the Space the pages move to.
  CHECK(DeleteSpaceLine(DeleteMode::kMove, u"Work") == u"Its tabs and folders move to \u201cWork\u201d.");
  CHECK(DeleteSpaceLine(DeleteMode::kArchive, u"Work") == DeleteSpaceLine(DeleteMode::kArchive));
  // Archive and Move are one exclusive group: whichever was picked last is the only one checked, and picking Archive again
  // after Move leaves Archive (never both, never Move left over). The deletion is read from that state.
  {
    DeleteChoice choice;
    CHECK(choice.ArchiveChecked() && !choice.MoveChecked());  // Archive starts checked
    choice.Pick(DeleteMode::kMove);
    CHECK(choice.MoveChecked() && !choice.ArchiveChecked());
    CHECK(ConfirmedDeletion(choice.mode(), "d", spaces, "b").mode == DeleteMode::kMove);
    choice.Pick(DeleteMode::kArchive);
    CHECK(choice.ArchiveChecked() && !choice.MoveChecked());
    CHECK(ConfirmedDeletion(choice.mode(), "d", spaces, "b").mode == DeleteMode::kArchive);
    choice.Pick(DeleteMode::kArchive);  // Archive clicked again: still Archive
    CHECK(choice.ArchiveChecked() && !choice.MoveChecked());
  }
  // A stale dialog: the Spaces are counted when the deletion is made. A draft never counts as the Space that stays.
  CHECK(CanRemoveSpace(2, false) && !CanRemoveSpace(1, false) && !CanRemoveSpace(0, false));
  CHECK(CanRemoveSpace(1, true) && !CanRemoveSpace(0, true));  // a draft goes while a real Space stays
  // "A" has pins and "B" exists; elsewhere a draft is open and B is deleted: only A and the draft remain, so A cannot be deleted.
  CHECK(CanCommitDeletion({{"a", false}, {"b", false}, {"draft", true}}, "a"));
  CHECK(!CanCommitDeletion({{"a", false}, {"draft", true}}, "a"));
  CHECK(CanCommitDeletion({{"a", false}, {"draft", true}}, "draft"));  // cancelling the draft is fine
  CHECK(!CanCommitDeletion({{"a", false}}, "a"));
  CHECK(!CanCommitDeletion({{"a", false}, {"b", false}}, "gone"));
  CHECK(NonDraftSpaces({{"a", false}, {"c", true}, {"d", false}}) == 2u);
  // Move waits for a running import: the dialog then offers the Archive only.
  CHECK(MoveOffered(1, false) && !MoveOffered(0, false) && !MoveOffered(1, true) && !MoveOffered(3, true));
  // With two real Spaces, the one chosen going leaves the deleted one the last: the note is still said (never silently).
  {
    const std::vector<MoveSpaceOption> only_a = {{"a", false}};
    const DeleteAsk gone = ConfirmedDeletion(DeleteMode::kMove, "b", only_a, "a");
    CHECK(gone.target_gone && !CanCommitDeletion(only_a, "a") && ShouldTellTargetGone(gone, only_a, "a"));
    CHECK(!ShouldTellTargetGone(gone, {{"c", false}}, "a"));  // the Space to delete is gone too: nothing to say
    CHECK(!ShouldTellTargetGone(ConfirmedDeletion(DeleteMode::kArchive, "", only_a, "a"), only_a, "a"));
  }
  // Delete Space -> Move is a sequence of ordinary operations, the Space removed last and only when every move was made.
  {
    using S = MoveSpaceStep;
    CHECK(MoveSpaceStepsInOrder({S::kMakePending, S::kCreateFolders, S::kMovePins, S::kMoveToday, S::kRemoveFolders, S::kRemoveSpace}));
    CHECK(MoveSpaceStepsInOrder({S::kMakePending, S::kMovePins, S::kMoveToday, S::kRemoveFolders, S::kRemoveSpace}));  // (folder limit: no separate create write)
    CHECK(!MoveSpaceStepsInOrder({S::kMakePending, S::kCreateFolders, S::kRemoveSpace, S::kMovePins}));                  // the Space goes last
    CHECK(!MoveSpaceStepsInOrder({S::kMakePending, S::kCreateFolders, S::kRemoveFolders, S::kMovePins, S::kRemoveSpace}));  // old folders after the moves
    CHECK(!MoveSpaceStepsInOrder({S::kMakePending, S::kCreateFolders, S::kRemoveSpace}));                                 // no removal without the moves
    CHECK(!MoveSpaceStepsInOrder({S::kMovePins, S::kCreateFolders}));                                                      // folders before the pins that go into them
    CHECK(!MoveSpaceStepsInOrder({S::kMovePins, S::kMovePins, S::kRemoveSpace}));
    CHECK(MoveSpaceStepsInOrder({S::kMakePending, S::kCreateFolders, S::kMovePins}));  // a move that stopped before the removals is still in order
    CHECK(MayRemoveSourceSpace(0) && !MayRemoveSourceSpace(1) && !MayRemoveSourceSpace(40));
    // A split view Move rebuilt must be ONE native split in ONE window before the Space may go (the same decision DeleteSpaceMoving takes from the panes it reads in the Profile's windows).
    // (One sighting per pinned tab holding a pane's page: {pane, window, split}; split -1 is a plain pin.)
    const auto one = [](size_t panes, std::vector<PaneSighting> seen) { return PanesAreOneSplit({panes, std::move(seen)}); };
    CHECK(one(2, {{0, 1, 7}, {1, 1, 7}}));                      // both panes in one split of one window
    CHECK(!one(2, {{0, 1, -1}, {1, 1, -1}}));                   // both open, side by side as two plain pins: not a split
    CHECK(!one(2, {{0, 2, -1}, {1, 1, 4}}));                    // one pane another window holds (plain), the partner joined nowhere
    CHECK(!one(2, {{0, 1, 4}, {1, 2, 4}}));                     // the same split number in two windows: not one split in one window
    CHECK(!one(2, {{0, 1, 4}, {1, 1, 5}}));                     // two splits
    CHECK(!one(2, {{0, 1, 4}}));                                // a pane no tab holds
    CHECK(!one(2, {}) && !one(0, {}) && !one(1, {{0, 1, 4}}));
    // A plain copy of A in window 1 and A|B joined in window 2 (the window that received the Move): joined. Decided per native split, never by pairing the first sighting of each pane across windows.
    CHECK(one(2, {{0, 1, -1}, {0, 2, 3}, {1, 2, 3}}));
    CHECK(one(2, {{0, 1, -1}, {1, 1, -1}, {0, 2, 3}, {1, 2, 3}}));                       // plain copies of both in window 1 too
    CHECK(!one(2, {{0, 1, -1}, {0, 2, -1}, {1, 2, 3}}));                                  // B joined with something else only: A and B never share a split
    CHECK(!one(2, {{0, 1, 3}, {1, 2, 3}}));                                               // the same number in two windows is two splits
    CHECK(SplitsNotJoined({}) == 0 && SplitsNotJoined({{2, {{0, 1, 7}, {1, 1, 7}}}}) == 0);
    // Both ids open somewhere (the old check) while one pane stays a plain pin of another window: the Move counts a move not made, so the Space and its split record stay.
    const size_t not_joined = SplitsNotJoined({{2, {{0, 1, 7}, {1, 1, 7}}}, {2, {{0, 2, -1}, {1, 1, 3}}}});
    CHECK(not_joined == 1 && !MayRemoveSourceSpace(not_joined));
    // A Move that moved both tabs but could not join them leaves an imported split record not made, its panes plain pins and no pin pending: the Space still holds it (Delete asks, nothing is retired as an
    // empty Space's), and a retry joins it again once the panes are one plain pin each in one place.
    CHECK(SplitRecordHeld({.record_made = false, .in_space = true, .panes = 2, .plain_open = 2}));
    CHECK(AskBeforeDeleting({.unjoined_splits = 1}).dialog && SpaceHasPins({.unjoined_splits = 1}));
    CHECK(!SplitRecordHeld({.record_made = true, .in_space = true, .panes = 2, .plain_open = 2}));   // already joined (record marked made)
    CHECK(!SplitRecordHeld({.record_made = false, .in_space = false, .panes = 2, .plain_open = 2}));  // another Space's record
    CHECK(!SplitRecordHeld({.record_made = false, .in_space = true, .panes = 2, .plain_open = 1}));    // a pane is no plain pin (closed, or in a split)
    CHECK(!SplitRecordHeld({.record_made = false, .in_space = true, .panes = 0, .plain_open = 0}));
    CHECK(SplitJoinRetried({.record_made = false, .in_space = true, .panes = 2, .plain_open = 2}, true));
    CHECK(!SplitJoinRetried({.record_made = false, .in_space = true, .panes = 2, .plain_open = 2}, false));  // panes in different places: asked about, not joined
    CHECK(!SplitJoinRetried({.record_made = true, .in_space = true, .panes = 2, .plain_open = 2}, true));    // a split already made is never made again
  }
  // The last Space of a Profile (owner decision 2026-12-13, as Arc): allowed while another Profile has a Space, the very last Space of every Profile stays.
  CHECK(DeleteKindOf(2, 0) == DeleteKind::kNormal && DeleteKindOf(5, 3) == DeleteKind::kNormal);
  CHECK(DeleteKindOf(1, 1) == DeleteKind::kLastOfProfile && DeleteKindOf(1, 7) == DeleteKind::kLastOfProfile);
  CHECK(DeleteKindOf(1, 0) == DeleteKind::kOnlySpaceOfAll);
  CHECK(DeleteKindOf(0, 4) == DeleteKind::kNotASpace && DeleteKindOf(0, 0) == DeleteKind::kNotASpace);
  CHECK(DeleteKindAllows(DeleteKind::kNormal) && DeleteKindAllows(DeleteKind::kLastOfProfile));
  CHECK(!DeleteKindAllows(DeleteKind::kOnlySpaceOfAll) && !DeleteKindAllows(DeleteKind::kNotASpace));
  // The grey line under a disabled Delete Space says why, and is empty when it is not disabled.
  CHECK(DeleteDisabledReason(DeleteKind::kNormal, true, true).empty());
  CHECK(DeleteDisabledReason(DeleteKind::kLastOfProfile, true, true).empty());
  CHECK(DeleteDisabledReason(DeleteKind::kOnlySpaceOfAll, true, true) == u"Your only Space");
  CHECK(DeleteDisabledReason(DeleteKind::kNotASpace, true, true) == u"Still being made");
  CHECK(DeleteDisabledReason(DeleteKind::kNormal, false, true) == u"Spaces can't be changed here");
  CHECK(DeleteDisabledReason(DeleteKind::kNormal, true, false) == u"The Archive isn't available");
  CHECK(DeleteDisabledReason(DeleteKind::kOnlySpaceOfAll, true, false) == u"Your only Space");  // the reason that cannot change comes first
  // The Profile's last real Space, committed again when the deletion is made (a draft never counts, another Profile must still have a Space).
  CHECK(IsLastRealSpace({{"a", false}}, "a") && IsLastRealSpace({{"a", false}, {"draft", true}}, "a"));
  CHECK(!IsLastRealSpace({{"a", false}, {"b", false}}, "a") && !IsLastRealSpace({{"a", false}}, "gone") && !IsLastRealSpace({{"draft", true}}, "draft"));
  CHECK(CanCommitLastDeletion({{"a", false}}, "a", 1) && !CanCommitLastDeletion({{"a", false}}, "a", 0));
  CHECK(!CanCommitLastDeletion({{"a", false}, {"b", false}}, "a", 3));
  // A Space being made in another window of the Profile (one real Space and a draft) stops it BEFORE anything closes: the registry could not become empty with the draft in it, and a deletion that
  // archived and closed first would be half done. Drafts are told apart in the menu too.
  CHECK(LastDeletionBlock({{"a", false}, {"draft", true}}, "a", 3) == LastBlock::kDraftOpen);
  CHECK(!CanCommitLastDeletion({{"a", false}, {"draft", true}}, "a", 3));
  CHECK(LastDeletionBlock({{"a", false}}, "a", 0) == LastBlock::kNoPlace && LastDeletionBlock({{"a", false}}, "a", 2) == LastBlock::kNone);
  CHECK(LastDeletionBlock({{"a", false}, {"b", false}}, "a", 2) == LastBlock::kNotLast && LastDeletionBlock({{"a", false}}, "gone", 2) == LastBlock::kNotLast);
  CHECK(DeleteKindOf(1, 2, /*drafts=*/1) == DeleteKind::kDraftOpen && DeleteKindOf(1, 2, 0) == DeleteKind::kLastOfProfile);
  CHECK(DeleteKindOf(1, 0, 1) == DeleteKind::kOnlySpaceOfAll && DeleteKindOf(2, 0, 1) == DeleteKind::kNormal);  // (a Profile's other Space stays: a draft does not matter)
  CHECK(!DeleteKindAllows(DeleteKind::kDraftOpen) && DeleteDisabledReason(DeleteKind::kDraftOpen, true, true) == u"Finish the new Space first");
  // Where the pages go: only a Profile that shows a Space of its own counts. A Profile that is not loaded and a Profile with no Space (one whose last Space was deleted: "Not used") are no place:
  // opening one would give it a Home the pages were never checked against, and the next Profile's only Space would be deletable just because of it.
  CHECK(SpacesElsewhere({}) == 0u);
  CHECK(SpacesElsewhere({{"p2", "s2", 3}}) == 3u);
  CHECK(SpacesElsewhere({{"p2", "", 0}}) == 0u);  // not loaded, or no Space
  CHECK(SpacesElsewhere({{"p2", "s2", 2}, {"p3", "", 0}}) == 2u);
  CHECK(SpacesElsewhere({{"p2", "", 0}, {"p3", "", 0}}) == 0u);
  CHECK(!LastSpaceDestination({}));
  CHECK(LastSpaceDestination({{"p2", "", 0}, {"p3", "s3", 1}}) == 1u);
  CHECK(LastSpaceDestination({{"p2", "s2", 2}, {"p3", "s3", 1}}) == 0u);
  CHECK(!LastSpaceDestination({{"p2", "", 0}}));
  // A, B: A's last Space goes into B; A (no Space) stays in the row's list, and B's only Space is then the very last one: it stays.
  CHECK(DeleteKindOf(1, SpacesElsewhere({{"A", "", 0}})) == DeleteKind::kOnlySpaceOfAll);
  // Only one Space deletion at a time: a second request while one runs is refused.
  CHECK(MayStartDeletion(false) && !MayStartDeletion(true));
  CHECK(!DeletionRunning(0, 5000) && DeletionRunning(1000, 1001) && DeletionRunning(1000, 1000 + kDeletionStaleMs - 1) && !DeletionRunning(1000, 1000 + kDeletionStaleMs));
  CHECK(std::u16string(kDeleteBusyNote).find(u"Nothing was changed") != std::u16string::npos);
  // The last Space is removed at the commit only when nothing changed since it was chosen: the Profile's Spaces are the same (a draft made or a Space added meanwhile stops it), the window left the Profile, the Space it
  // moved to is still real, and another Profile still shows a Space.
  {
    const std::vector<MoveSpaceOption> chosen_spaces = {{"a", false}};
    CHECK(MayFinishLastDeletion(chosen_spaces, {{"a", false}}, "a", true, true, 2));
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", false}, {"draft", true}}, "a", true, true, 2));  // a Space being made meanwhile
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", false}, {"b", false}}, "a", true, true, 2));     // a Space added meanwhile (no longer the last)
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"b", false}}, "a", true, true, 2));                   // the Space is gone or replaced
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", true}}, "a", true, true, 2));                    // the Space became a draft
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", false}}, "a", false, true, 2));                  // the window did not leave the Profile
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", false}}, "a", true, false, 2));                  // the Space it moved to is gone
    CHECK(!MayFinishLastDeletion(chosen_spaces, {{"a", false}}, "a", true, true, 0));                   // no other Profile shows a Space any more
    // A Space another computer deleted goes only when every page of it can go into the Archive: the Archive usable, and no page it cannot hold.
    CHECK(SyncMayDeleteSpace(true, 0));
    CHECK(!SyncMayDeleteSpace(false, 0));  // no restore service behind the Archive: the ordinary deletion would close the pages without a record
    CHECK(!SyncMayDeleteSpace(true, 1) && !SyncMayDeleteSpace(false, 3));  // a data: document or an extension page in the Space
    // A page shows nothing only by what the tab really holds: Crescent's own new-tab page (IsSpaceFiller says so), or a blank page with no history. An extension's new-tab page (the tab says chrome://newtab, the
    // filler check says no) and a blank page with history behind it, a pin, a split pane are pages.
    CHECK(PageShowsNothing(/*is_space_filler=*/true, false, false, 1, false));
    CHECK(PageShowsNothing(false, false, false, 1, /*blank=*/true) && PageShowsNothing(false, false, false, 0, true));
    CHECK(!PageShowsNothing(false, false, false, 1, false));  // an extension's new-tab page: not the filler, not blank
    CHECK(!PageShowsNothing(false, false, false, 2, true));   // about:blank with history behind it
    CHECK(!PageShowsNothing(false, /*pinned=*/true, false, 1, true) && !PageShowsNothing(false, false, /*split=*/true, 1, true));
    // A restored tab that never loaded is judged by its saved last entry: empty or about:blank is nothing; a saved data: or extension address (a page the Archive skips) is not.
    CHECK(UnloadedPageShowsNothing(false, false, false) && UnloadedPageShowsNothing(true, true, false));
    CHECK(!UnloadedPageShowsNothing(true, false, false));  // a saved data: document or extension page
    CHECK(!UnloadedPageShowsNothing(true, true, true) && !UnloadedPageShowsNothing(false, false, true));  // a page on its way in
    // Every refused deletion of a Space another computer made is asked for again, not only a Profile's last.
    CHECK(SyncDeletionWaits(true, false, false) && !SyncDeletionWaits(true, false, true) && !SyncDeletionWaits(false, false, false));
    CHECK(SyncDeletionWaits(false, true, false) && !SyncDeletionWaits(false, true, true));  // (a marked Space or folder that has to be empty is asked for again too)
    // Sync asks for a Profile's last Space to go every round; the same Space is tried once in a few minutes (no repeated note, nothing worked out again), and again after a clock that went back.
    CHECK(MaySyncTryDeletion(0, 1000));
    CHECK(!MaySyncTryDeletion(1000, 1000 + 1) && !MaySyncTryDeletion(1000, 1000 + kSyncDeletionRetryMs - 1) && MaySyncTryDeletion(1000, 1000 + kSyncDeletionRetryMs) && MaySyncTryDeletion(5000, 1000));
    // The outcome of the hand-off is looked at, not only that it ended: the old window hidden (or gone), the other Profile's window on screen with the Space it was handed to.
    CHECK(HandOffTookEffect(true, true, true));
    CHECK(!HandOffTookEffect(false, true, true));   // the old window still shows the Space (the swap was dropped or aborted)
    CHECK(!HandOffTookEffect(true, false, true));   // the other window is not on screen
    CHECK(!HandOffTookEffect(true, true, false));   // it shows another Space
    // Every Space deleted as a Profile's last stays named (a second deletion before the first was sent keeps the first's Hub check).
    CHECK(AddTrashedSpace("", "a") == "a");
    CHECK(AddTrashedSpace("a", "b") == "a,b");
    CHECK(AddTrashedSpace("a,b", "a") == "b,a");
    CHECK(AddTrashedSpace("a", "") == "a" && AddTrashedSpace("a", "x,y") == "a");
    CHECK(TrashedSpaces("a,,b,a") == std::vector<std::string>({"a", "b"}));
    {
      std::string many;
      for (int i = 0; i < 40; ++i) many = AddTrashedSpace(many, "s" + std::to_string(i));
      const std::vector<std::string> kept = TrashedSpaces(many);
      CHECK(kept.size() == kTrashedSpacesKept && kept.front() == "s8" && kept.back() == "s39");
    }
    // Each deletion has its own token: a late end of an expired one does not own the guard a newer one holds.
    CHECK(OwnsDeletionGuard(3, 3) && !OwnsDeletionGuard(4, 3) && !OwnsDeletionGuard(0, 0));
    CHECK(SameSpaces({{"a", false}, {"b", true}}, {{"b", true}, {"a", false}}) && !SameSpaces({{"a", false}}, {{"a", false}, {"a", false}}));
    CHECK(std::u16string(kLastSpaceChangedNote).find(u"Nothing was deleted") != std::u16string::npos);
  }
  // Archived Tabs lists a Profile's Archive under its own header only when the Profile has no Spaces.
  CHECK(ListsArchiveAsNotUsed(0) && !ListsArchiveAsNotUsed(1) && !ListsArchiveAsNotUsed(7));
  CHECK(NotUsedArchiveHeader(u"Work") == u"From “Work”");
  // Escape: only Crescent's own start page (the one Create mode shows) leaves; about:blank, an empty address and Chromium's new tab page keep their own Escape.
  CHECK(CreateModeBlankPage("chrome", "crescent-start"));
  CHECK(!CreateModeBlankPage("about", "") && !CreateModeBlankPage("", "") && !CreateModeBlankPage("chrome", "newtab") && !CreateModeBlankPage("https", "crescent-start"));
  std::cout << "SPACE_DELETE_PASS\n";
}

void SplitRowTextPolicy() {
  using namespace crescent;
  // The titles are joined in the split's order by a bar; an empty title leaves no stray bar.
  CHECK(JoinSplitTitles({u"Coiled", u"Compute Engine"}) == u"Coiled | Compute Engine");
  CHECK(JoinSplitTitles({u"", u"Compute Engine"}) == u"Compute Engine");
  CHECK(JoinSplitTitles({u"A", u""}) == u"A");
  CHECK(JoinSplitTitles({u"A", u"B", u"C"}) == u"A | B | C");
  CHECK(JoinSplitTitles({u"", u""}, u"example.com") == u"example.com");
  CHECK(JoinSplitTitles({}).empty());
  // A stored split opens as one split view of the pages that can, the rest as tabs beside it; no page is dropped.
  auto plan = PlanSplitOpen({true, true}, 2);
  CHECK((plan.split == std::vector<size_t>{0, 1}) && plan.tabs.empty() && plan.lost.empty());
  plan = PlanSplitOpen({true, true, true, true}, 2);
  CHECK((plan.split == std::vector<size_t>{0, 1}) && (plan.tabs == std::vector<size_t>{2, 3}));
  plan = PlanSplitOpen({true, false, true}, 2);
  CHECK((plan.split == std::vector<size_t>{0, 2}) && plan.tabs.empty() && (plan.lost == std::vector<size_t>{1}));
  plan = PlanSplitOpen({false, true}, 2);  // one page alone is a tab
  CHECK(plan.split.empty() && (plan.tabs == std::vector<size_t>{1}) && (plan.lost == std::vector<size_t>{0}));
  plan = PlanSplitOpen({true, true, true}, 4);
  CHECK((plan.split == std::vector<size_t>{0, 1, 2}) && plan.tabs.empty());
  size_t kept = 0;
  for (const auto& openable : std::vector<std::vector<bool>>{{true, true, true, true, true}, {true, false}, {false, false, true}}) {
    const auto each = PlanSplitOpen(openable, 2);
    kept = each.split.size() + each.tabs.size() + each.lost.size();
    CHECK_EQ(kept, openable.size());
  }
  // The Cmd+T bar: a split view is one result, scored by its best page, its pages never also alone.
  std::vector<BarTabCandidate> found = {{.tab = 0, .split = -1, .score = 10},
                                        {.tab = 1, .split = 7, .score = 20},
                                        {.tab = 2, .split = 7, .score = 90},
                                        {.tab = 3, .split = -1, .score = 5}};
  auto grouped = GroupBarTabs(found);
  CHECK_EQ(grouped.size(), 3u);
  CHECK(grouped[0].tab == 0 && grouped[1].split == 7 && grouped[1].score == 90 && grouped[2].tab == 3);
  // One page of it matching is enough (the other has score 0, and is still not listed alone).
  grouped = GroupBarTabs({{.tab = 1, .split = 7, .score = 0}, {.tab = 2, .split = 7, .score = 40}});
  CHECK(grouped.size() == 1 && grouped[0].score == 40);
  // The split view the bar was opened over is not offered, nor either of its pages.
  grouped = GroupBarTabs({{.tab = 1, .split = 7, .score = 50, .excluded = true}, {.tab = 2, .split = 7, .score = 60},
                          {.tab = 4, .split = -1, .score = 30}});
  CHECK(grouped.size() == 1 && grouped[0].tab == 4);
  std::cout << "SPLIT_ROW_TEXT_PASS\n";
}

void DownloadIndicator() {
  using namespace crescent;
  // The button counts what is transferring now: not a paused or held download,
  // not the browser's own or an extension being installed, nothing finished,
  // failed or cancelled.
  CHECK(CountsAsActive({.in_progress = true}));
  CHECK(!CountsAsActive({}));  // Finished, failed or cancelled.
  CHECK(!CountsAsActive({.in_progress = true, .paused = true}));
  CHECK(!CountsAsActive({.in_progress = true, .held = true}));
  CHECK(!CountsAsActive({.in_progress = true, .awaiting_target = true}));  // At the Save panel.
  CHECK(!CountsAsActive({.in_progress = true, .transient = true}));
  CHECK(!CountsAsActive({.in_progress = true, .extension_install = true}));
  CHECK(DownloadBadgeText(0).empty() && DownloadBadgeText(-1).empty());
  CHECK(DownloadBadgeText(1) == u"1" && DownloadBadgeText(42) == u"42");
  CHECK(DownloadBadgeText(99) == u"99" && DownloadBadgeText(100) == u"99+" && DownloadBadgeText(5000) == u"99+");
  // VoiceOver hears the count after the button's own name.
  CHECK(DownloadButtonName(u"Library", 0) == u"Library");
  CHECK(DownloadButtonName(u"Library", 1) == u"Library, 1 download in progress");
  CHECK(DownloadButtonName(u"Downloads", 3) == u"Downloads, 3 downloads in progress");
  CHECK(DownloadButtonName(u"Downloads", 120) == u"Downloads, 120 downloads in progress");

  // The hover list: the newest, as many as it holds; every unfinished one even
  // when older or when more than that run.
  const auto rows = [](std::vector<bool> under_way) { return RecentDownloadRows(under_way, 5); };
  CHECK(rows({}).empty());
  CHECK(rows({false, false, false}) == (std::vector<size_t>{0, 1, 2}));
  CHECK(rows({false, false, false, false, false, false, false}) == (std::vector<size_t>{0, 1, 2, 3, 4}));
  // An old download still running keeps its row and takes one of the others' places.
  CHECK(rows({false, false, false, false, false, false, true}) == (std::vector<size_t>{0, 1, 2, 3, 6}));
  CHECK(rows({true, false, false, false, false, false}) == (std::vector<size_t>{0, 1, 2, 3, 4}));
  // More than five running: all of them, no finished one.
  CHECK(rows({true, true, false, true, true, true, false, true}) == (std::vector<size_t>{0, 1, 3, 4, 5, 7}));
  CHECK_EQ(RecentDownloadRows(std::vector<bool>(500, false)).size(), kRecentDownloads);
  CHECK_EQ(RecentDownloadRows(std::vector<bool>(90, true)).size(), 90u);

  // A row's second line: when, then the site.
  CHECK(DownloadWhereFrom(base::Minutes(10), true, u"Dec 4", u"example.com") == u"10 min ago · example.com");
  CHECK(DownloadWhereFrom(base::Hours(3), true, u"Dec 4", u"") == u"3 hr ago");
  CHECK(DownloadWhereFrom(base::Seconds(3), true, u"Dec 4", u"") == u"Just now");
  CHECK(DownloadWhereFrom(-base::Hours(2), false, u"Dec 4", u"") == u"Just now");  // A clock set back.
  CHECK(DownloadWhereFrom(base::Minutes(20), false, u"Dec 4", u"") == u"Dec 4");  // Before midnight.
  CHECK(DownloadWhereFrom(base::Days(40), false, u"Dec 4", u"a.example") == u"Dec 4 · a.example");
  CHECK(DownloadWhereFrom(std::nullopt, false, u"", u"a.example") == u"Earlier · a.example");
  CHECK(DownloadGroupName(true) == u"Today" && DownloadGroupName(false) == u"Earlier");

  // When a download started, in whole units, singular and plural.
  CHECK(DownloadAgeText(std::nullopt) == u"Earlier");
  CHECK(DownloadAgeText(base::TimeDelta()) == u"Just now");
  CHECK(DownloadAgeText(base::Seconds(59)) == u"Just now");
  CHECK(DownloadAgeText(-base::Hours(2)) == u"Just now");  // A clock set back.
  CHECK(DownloadAgeText(base::Minutes(1)) == u"1 minute ago");
  CHECK(DownloadAgeText(base::Minutes(59)) == u"59 minutes ago");
  CHECK(DownloadAgeText(base::Hours(1)) == u"1 hour ago");
  CHECK(DownloadAgeText(base::Hours(22) + base::Minutes(40)) == u"22 hours ago");
  CHECK(DownloadAgeText(base::Days(1)) == u"1 day ago");
  CHECK(DownloadAgeText(base::Days(2) + base::Hours(23)) == u"2 days ago");

  // What flies, and where to. Reduced motion, a window that is not on screen
  // and a full-screen video fly nothing.
  const base::TimeTicks now = base::TimeTicks() + base::Seconds(500);
  DownloadFlightInput flight{.button_on_screen = true, .now = now};
  CHECK(DownloadFlightTo(flight) == DownloadFlightTarget::kButton);
  DownloadFlightInput still = flight;
  still.reduced_motion = true;
  CHECK(DownloadFlightTo(still) == DownloadFlightTarget::kNone);
  DownloadFlightInput away = flight;
  away.window_on_screen = false;
  CHECK(DownloadFlightTo(away) == DownloadFlightTarget::kNone);
  DownloadFlightInput video = flight;
  video.content_fullscreen = true;
  CHECK(DownloadFlightTo(video) == DownloadFlightTarget::kNone);
  // No button on screen: the sidebar's corner, but nothing with tabs on top.
  DownloadFlightInput hidden = flight;
  hidden.button_on_screen = false;
  CHECK(DownloadFlightTo(hidden) == DownloadFlightTarget::kCorner);
  hidden.vertical_tabs = false;
  CHECK(DownloadFlightTo(hidden) == DownloadFlightTarget::kNone);
  // A burst flies one file per gap.
  DownloadFlightInput burst = flight;
  burst.last_flight = now - base::Milliseconds(149);
  CHECK(DownloadFlightTo(burst) == DownloadFlightTarget::kNone);
  burst.last_flight = now - kDownloadFlightGap;
  CHECK(DownloadFlightTo(burst) == DownloadFlightTarget::kButton);

  // The path: from the start to the end, across first and then dropping, never
  // outside the two points, shrinking and fading out as it arrives.
  for (const auto& [start, end] : {std::pair{gfx::PointF(800, 300), gfx::PointF(24, 780)},
                                   std::pair{gfx::PointF(300, 400), gfx::PointF(900, 20)}}) {
    const auto first = DownloadFlightAt(start, end, 0.0);
    const auto last = DownloadFlightAt(start, end, 1.0);
    CHECK(first.center == start && last.center == end);
    CHECK_EQ(first.opacity, 0.f);
    CHECK_EQ(last.opacity, 0.f);
    CHECK(last.scale < 0.35f);
    gfx::PointF before = start;
    for (int step = 1; step <= 100; ++step) {
      const double t = step / 100.0;
      const auto frame = DownloadFlightAt(start, end, t);
      CHECK(frame.scale > 0.f && frame.scale <= 1.f && frame.opacity >= 0.f && frame.opacity <= 1.f);
      CHECK(std::abs(frame.center.x() - end.x()) <= std::abs(before.x() - end.x()) + 0.01);
      CHECK(std::abs(frame.center.y() - end.y()) <= std::abs(before.y() - end.y()) + 0.01);
      before = frame.center;
      if (t > 0.1 && t < 0.9) {
        // Across leads the drop.
        const double across = (frame.center.x() - start.x()) / (end.x() - start.x());
        const double drop = (frame.center.y() - start.y()) / (end.y() - start.y());
        CHECK_GT(across, drop);
      }
    }
    CHECK_EQ(DownloadFlightAt(start, end, 0.4).opacity, 1.f);
    CHECK_EQ(DownloadFlightAt(start, end, 0.4).scale, 1.f);
    CHECK(DownloadFlightAt(start, end, -3).center == start && DownloadFlightAt(start, end, 7).center == end);
  }

  // The hidden sidebar's corner: the bottom corner on its side, inside the window.
  const gfx::Rect window(0, 0, 1200, 800);
  const gfx::Rect left = DownloadCornerBounds(window, false);
  const gfx::Rect right = DownloadCornerBounds(window, true);
  CHECK(window.Contains(left) && window.Contains(right));
  CHECK_EQ(left.x(), 10);
  CHECK_EQ(left.bottom(), 790);
  CHECK_EQ(right.right(), 1190);
  CHECK_EQ(right.y(), left.y());
  CHECK(left.size() == right.size());
  CHECK(DownloadCornerBounds(gfx::Rect(5, 7, 600, 400), false).origin() == gfx::Point(15, 365));
  // Shown only while downloads run with the sidebar hidden and its card away.
  DownloadCornerInput corner{.sidebar_hidden = true, .active = 1};
  CHECK(ShowsDownloadCorner(corner));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = false, .active = 2}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .active = 0}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .card_shown = true, .active = 2}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .content_fullscreen = true, .active = 2}));

  // The count reads on its badge in every theme, preset, light and dark, and
  // with Increase Contrast; custom accents of any lightness too.
  const auto check_badge = [](const ThemeSettings& settings) {
    for (const bool dark : {false, true}) {
      for (const bool contrast : {false, true}) {
        const ThemeTokens tokens = AdjustThemeForAccessibility(ResolveTheme(settings, dark), false, contrast);
        const DownloadBadgeColors badge = DownloadBadge(tokens, contrast);
        CHECK_EQ(themecolor::A(badge.fill), 0xFFu);
        CHECK_GE(themecolor::Contrast(badge.fill, badge.text), 4.5) << settings.theme.id << contrast;
        if (contrast) CHECK_EQ(badge.fill, tokens.text | 0xFF000000u);
      }
    }
  };
  for (Theme theme : kAllThemes) {
    ThemeSettings settings;
    settings.theme = theme;
    check_badge(settings);
    for (const ThemePreset& preset : ThemePresets(theme)) {
      settings.preset = preset.id;
      check_badge(settings);
    }
    for (const PrismColor custom : {PrismRGB(0x77, 0x77, 0x77), PrismRGB(0xFF, 0xFF, 0x00),
                                    PrismRGB(0x00, 0x00, 0x00), PrismRGB(0xFF, 0xFF, 0xFF)}) {
      settings.custom1 = custom;
      check_badge(settings);
    }
  }
  std::cout << "DOWNLOAD_INDICATOR_PASS\n";
}

// The ring around the download button: the first download in the list that runs,
// a paused one when none does, full once one finished and nobody looked, and
// none otherwise; its colours read in every theme.
void DownloadRingRules() {
  using namespace crescent;
  using State = DownloadRing::State;
  CHECK(!DownloadRingOf({}, false).shown());
  CHECK(DownloadRingOf({}, true) == (DownloadRing{State::kFinished, 1.0}));
  CHECK(DownloadRingOf({{.started = 1, .received = 25, .total = 100}}, false) == (DownloadRing{State::kRunning, 0.25}));
  // Something running outranks one that finished.
  CHECK(DownloadRingOf({{.started = 1, .received = 25, .total = 100}}, true) == (DownloadRing{State::kRunning, 0.25}));
  // The newest is first in the list, whatever order they are given in.
  const DownloadUnderWay older{.started = 1, .received = 90, .total = 100}, newer{.started = 2, .received = 10, .total = 100};
  CHECK(DownloadRingOf({older, newer}, false) == (DownloadRing{State::kRunning, 0.1}));
  CHECK(DownloadRingOf({newer, older}, false) == (DownloadRing{State::kRunning, 0.1}));
  // A paused one gives way to one that runs, and shows when it is alone.
  const DownloadUnderWay paused{.started = 3, .paused = true, .received = 40, .total = 100};
  CHECK(DownloadRingOf({older, paused, newer}, false) == (DownloadRing{State::kRunning, 0.1}));
  CHECK(DownloadRingOf({paused}, false) == (DownloadRing{State::kPaused, 0.4}));
  // Nobody knows how long it is: it turns; paused, it stands empty.
  CHECK(DownloadRingOf({{.started = 1, .received = 500}}, false) == (DownloadRing{State::kRunning, std::nullopt}));
  CHECK(DownloadRingOf({{.started = 1, .paused = true, .received = 500}}, false) == (DownloadRing{State::kPaused, 0.0}));
  // A server that sends more than it said.
  CHECK_EQ(*DownloadFilled({.received = 300, .total = 200}), 1.0);
  // The ring stands for one download; the count joins from the second on.
  CHECK(!ShowsDownloadCount(0, false) && ShowsDownloadCount(1, false));
  CHECK(!ShowsDownloadCount(1, true) && ShowsDownloadCount(2, true));
  // VoiceOver hears that one finished, while nothing else is to say.
  CHECK(DownloadButtonName(u"Downloads", 0, 0, true) == u"Downloads, download finished");
  CHECK(DownloadButtonName(u"Downloads", 1, 0, true) == u"Downloads, 1 download in progress");
  // The list opens after a short while, and closes later than it takes to get
  // from the button to the list.
  CHECK(kDownloadListOpens >= base::Milliseconds(200) && kDownloadListOpens <= base::Milliseconds(600));
  CHECK(kDownloadListCloses >= base::Milliseconds(300));
  const auto check = [](const ThemeSettings& settings) {
    for (const bool dark : {false, true}) {
      for (const bool contrast : {false, true}) {
        const ThemeTokens tokens = AdjustThemeForAccessibility(ResolveTheme(settings, dark), false, contrast);
        for (const PrismColor behind : {tokens.sidebar_bottom, tokens.frame, tokens.panel}) {
          const DownloadRingColors ring = DownloadRingLook(tokens, behind, tokens.text, contrast);
          CHECK_EQ(themecolor::A(ring.fill), 0xFFu);
          CHECK_GE(themecolor::Contrast(ring.fill, behind | 0xFF000000u), contrast ? 4.5 : 3.0)
              << settings.theme.id << contrast;
          CHECK(themecolor::A(ring.track) > 0 && themecolor::A(ring.track) < 0x80u);
        }
      }
    }
  };
  for (Theme theme : kAllThemes) {
    ThemeSettings settings;
    settings.theme = theme;
    check(settings);
    for (const ThemePreset& preset : ThemePresets(theme)) {
      settings.preset = preset.id;
      check(settings);
    }
    for (const PrismColor custom : {PrismRGB(0x77, 0x77, 0x77), PrismRGB(0xFF, 0xFF, 0x00),
                                    PrismRGB(0x00, 0x00, 0x00), PrismRGB(0xFF, 0xFF, 0xFF)}) {
      settings.custom1 = custom;
      check(settings);
    }
  }
  std::cout << "DOWNLOAD_RING_PASS\n";
}

// A download waiting for a choice (crescent/download_choices.h) marks the
// buttons: their names say it, the hidden sidebar's corner shows, and the mark
// reads in every theme.
void DownloadWarningMarks() {
  using namespace crescent;
  CHECK(DownloadButtonName(u"Library", 0, 1) == u"Library, 1 download needs your choice");
  CHECK(DownloadButtonName(u"Downloads", 2, 3) ==
        u"Downloads, 2 downloads in progress, 3 downloads need your choice");
  CHECK(ShowsDownloadCorner({.sidebar_hidden = true, .waiting = 1}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = false, .waiting = 1}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .card_shown = true, .waiting = 1}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .content_fullscreen = true, .waiting = 1}));
  const auto check = [](const ThemeSettings& settings) {
    for (const bool dark : {false, true}) {
      for (const bool contrast : {false, true}) {
        const ThemeTokens tokens = AdjustThemeForAccessibility(ResolveTheme(settings, dark), false, contrast);
        for (const PrismColor behind : {tokens.sidebar_bottom, tokens.frame, tokens.panel}) {
          const DownloadBadgeColors mark = DownloadWarningMark(behind | 0xFF000000u, contrast);
          CHECK_EQ(themecolor::A(mark.fill), 0xFFu);
          CHECK_GE(themecolor::Contrast(mark.fill, behind | 0xFF000000u), contrast ? 4.5 : 3.0)
              << settings.theme.id << contrast;
          CHECK_GE(themecolor::Contrast(mark.fill, mark.text), 3.0) << settings.theme.id << contrast;
        }
      }
    }
  };
  for (Theme theme : kAllThemes) {
    ThemeSettings settings;
    settings.theme = theme;
    check(settings);
    for (const ThemePreset& preset : ThemePresets(theme)) {
      settings.preset = preset.id;
      check(settings);
    }
    for (const PrismColor custom : {PrismRGB(0x77, 0x77, 0x77), PrismRGB(0xFF, 0xFF, 0x00),
                                    PrismRGB(0xF2, 0xA6, 0x0C), PrismRGB(0x00, 0x00, 0x00),
                                    PrismRGB(0xFF, 0xFF, 0xFF)}) {
      settings.custom1 = custom;
      check(settings);
    }
  }
  std::cout << "DOWNLOAD_WARNING_MARK_PASS\n";
}

// The hidden sidebar's corner while its list is open, when the counts need a
// new layout, and its clicks in a right-to-left window.
void DownloadCornerStays() {
  using namespace crescent;
  // The corner stays while its list is open, whatever the counts do.
  CHECK(ShowsDownloadCorner({.sidebar_hidden = true, .list_open = true}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = false, .list_open = true}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .card_shown = true, .list_open = true}));
  CHECK(!ShowsDownloadCorner({.sidebar_hidden = true, .content_fullscreen = true, .list_open = true}));
  // Counts change the layout only when the corner has to come or go.
  CHECK(DownloadCornerNeedsLayout({.sidebar_hidden = true, .active = 1}, /*shown=*/false));
  CHECK(!DownloadCornerNeedsLayout({.sidebar_hidden = true, .active = 4}, /*shown=*/true));
  CHECK(DownloadCornerNeedsLayout({.sidebar_hidden = true}, /*shown=*/true));
  CHECK(!DownloadCornerNeedsLayout({.sidebar_hidden = true, .list_open = true}, /*shown=*/true));
  CHECK(!DownloadCornerNeedsLayout({.sidebar_hidden = false, .active = 3, .waiting = 1}, /*shown=*/false));
  CHECK(!DownloadCornerNeedsLayout({.sidebar_hidden = true, .content_fullscreen = true, .active = 3},
                                   /*shown=*/false));
  // The corner's layout bounds are painted mirrored right to left: the point on
  // it is where it is painted.
  const gfx::Rect window(0, 0, 1200, 800);
  const gfx::Rect corner = DownloadCornerBounds(window, false);
  CHECK(DownloadCornerContains(corner, 1200, false, corner.CenterPoint()));
  CHECK(!DownloadCornerContains(corner, 1200, false, gfx::Point(1200 - corner.CenterPoint().x(), corner.y() + 1)));
  CHECK(DownloadCornerContains(corner, 1200, true, gfx::Point(1199 - corner.x(), corner.y())));
  CHECK(DownloadCornerContains(corner, 1200, true, gfx::Point(1200 - corner.right(), corner.bottom() - 1)));
  CHECK(!DownloadCornerContains(corner, 1200, true, corner.CenterPoint()));
  std::cout << "DOWNLOAD_CORNER_PASS\n";
}

// The sidebar's list inside the sidebar: full width, standing on the footer, as
// tall as its rows up to 70% of the sidebar, never above its top; a collapsed or
// narrow sidebar keeps the bubble.
void SidebarDownloadsList() {
  using namespace crescent;
  const gfx::Size sidebar(260, 900);
  CHECK(SidebarListBounds(sidebar, 850, 200) == gfx::Rect(0, 650, 260, 200));
  const gfx::Rect tall = SidebarListBounds(sidebar, 850, 2000);
  CHECK_EQ(tall.height(), 630);
  CHECK_EQ(tall.bottom(), 850);
  CHECK_EQ(tall.width(), 260);
  // Little room above the footer: the list stops at the sidebar's top.
  const gfx::Rect cramped = SidebarListBounds(gfx::Size(260, 300), 120, 400);
  CHECK_EQ(cramped.y(), 0);
  CHECK_EQ(cramped.bottom(), 120);
  // A footer reported below the sidebar: the list stays inside it.
  CHECK_EQ(SidebarListBounds(gfx::Size(260, 300), 500, 100).bottom(), 300);
  // An empty list still has its fade.
  CHECK_EQ(SidebarListBounds(sidebar, 850, 0).height(), kSidebarListFade);
  CHECK(SidebarListBounds(gfx::Size(0, 0), 0, 50).IsEmpty());
  // Over the Now Playing card, 111 tall: a short list covers it all, below its fade; a tall one is as tall as it is.
  CHECK_EQ(SidebarListOverCard(60, 850, 739), 111 + kSidebarListFade);
  CHECK_EQ(SidebarListOverCard(300, 850, 739), 300);
  CHECK_EQ(SidebarListOverCard(60, 850, 900), 60);
  CHECK(SidebarListFits(240, false));
  CHECK(!SidebarListFits(240, true));
  CHECK(!SidebarListFits(kSidebarListMinWidth - 1, false));
  std::cout << "SIDEBAR_DOWNLOADS_LIST_PASS\n";
}

// The line between the pinned area and Today is always drawn in the vertical sidebar, over an empty pinned area when
// nothing is pinned.
void PinnedDividerPolicy() {
  using namespace crescent;
  CHECK(PinnedDividerShown(/*vertical_strip=*/true));
  CHECK(!PinnedDividerShown(false));  // tabs on top
  // The empty drop row comes AFTER the content, a full row, whatever the content is.
  constexpr int kRow = 34, kGap = 6;
  {
    const EmptyPinDropRow bare = EmptyPinDropRowFor(0, kRow, 0, kGap);  // Nothing at all above it.
    CHECK(bare.present);
    CHECK_EQ(bare.top, 0);
    CHECK_EQ(bare.height, kRow);
    CHECK_EQ(PinnedAreaHeight(0, kRow, 0, kGap), kRow);
  }
  {
    // The Space title (34) and the Favorites hint card (60) over no pins: the row is under both, a gap below the hint,
    // and the area is as tall as all three. The old max(content, row) gave 94 and no row of its own.
    const int title = 34, hint = 60, content = title + kGap + hint;
    const EmptyPinDropRow row = EmptyPinDropRowFor(content, kRow, 0, kGap);
    CHECK(row.present);
    CHECK_EQ(row.top, content + kGap);
    CHECK_EQ(row.height, kRow);
    CHECK_EQ(PinnedAreaHeight(content, kRow, 0, kGap), content + kGap + kRow);
    CHECK(PinnedAreaHeight(content, kRow, 0, kGap) - row.top == kRow);  // Nothing of the row is used by the content.
    // A short title alone (shorter than a row) must not stand in for the row either.
    CHECK_EQ(PinnedAreaHeight(title, kRow, 0, kGap), title + kGap + kRow);
    CHECK_EQ(PinnedAreaHeight(20, kRow, 0, kGap), 20 + kGap + kRow);
  }
  {
    // Favorites only (a grid of tiles, no loose pinned rows) and folders only: the row follows them.
    const int favorites = 120, folders = 76, title = 34;
    CHECK_EQ(PinnedAreaHeight(title + kGap + favorites, kRow, 0, kGap), title + 2 * kGap + favorites + kRow);
    CHECK_EQ(EmptyPinDropRowFor(title + kGap + folders, kRow, 0, kGap).top, title + 2 * kGap + folders);
    CHECK_EQ(PinnedAreaHeight(title + kGap + folders, kRow, 0, kGap), title + 2 * kGap + folders + kRow);
  }
  // With visible pinned rows they are the drop target: nothing is added, whatever the height is.
  CHECK(!EmptyPinDropRowFor(150, kRow, 1, kGap).present);
  CHECK_EQ(PinnedAreaHeight(150, kRow, 3, kGap), 150);
  CHECK_EQ(PinnedAreaHeight(20, kRow, 1, kGap), 20);
  CHECK_EQ(PinnedAreaHeight(0, 0, 0, 0), 0);
  CHECK_EQ(PinnedAreaHeight(0, -5, 0, -2), 0);  // Nonsense sizes cost nothing.
  // Nothing pinned and nothing in Today: the area, the line and nothing below it.
  const PinnedDividerStack empty = StackPinnedAndToday(PinnedAreaHeight(0, kRow, 0, kGap), 1, 6, /*shown=*/true);
  CHECK(empty.shown);
  CHECK_EQ(empty.pinned_height, 34);
  CHECK_EQ(empty.divider_top, 40);
  CHECK_EQ(empty.today_top, 47);
  CHECK_EQ(empty.reserved, 13);
  // With pins (a Favorites grid, folders): the line follows them.
  const PinnedDividerStack pinned = StackPinnedAndToday(PinnedAreaHeight(150, kRow, 2, kGap), 1, 6, true);
  CHECK_EQ(pinned.divider_top, 156);
  CHECK_EQ(pinned.today_top, 163);
  // The line is the same whatever Today holds: only the pinned height moves it, so Cmd+D moves a tab across it.
  CHECK_EQ(pinned.today_top - pinned.divider_top, empty.today_top - empty.divider_top);
  // Hidden (tabs on top): Today follows the pinned area at once and nothing is reserved.
  const PinnedDividerStack none = StackPinnedAndToday(50, 1, 6, false);
  CHECK(!none.shown);
  CHECK_EQ(none.today_top, 50);
  CHECK_EQ(none.reserved, 0);
  // Today's first row, New Tab: under the line, a whole row, with the gap between rows before the first tab. It moves
  // Today's tabs down and nothing above it, whatever Today and the pinned area hold.
  {
    constexpr TodayNewTabRow kNewTab{.height = kRow, .gap = 2};
    const PinnedDividerStack row = StackPinnedAndToday(150, 1, 6, true, kNewTab);
    CHECK_EQ(row.divider_top, pinned.divider_top);
    CHECK_EQ(row.new_tab_top, pinned.today_top);
    CHECK_EQ(row.today_top, row.new_tab_top + kRow + 2);
    CHECK_EQ(row.today_top, 150 + row.reserved);
    CHECK_EQ(pinned.today_top, 150 + pinned.reserved);
    CHECK_EQ(StackPinnedAndToday(0, 1, 6, true, kNewTab).reserved, row.reserved);
    // Tight tab spacing: the first tab follows at once. No row at all: as before it.
    CHECK_EQ(StackPinnedAndToday(150, 1, 6, true, {.height = kRow, .gap = 0}).today_top, row.new_tab_top + kRow);
    CHECK_EQ(StackPinnedAndToday(150, 1, 6, true, {.height = 0, .gap = 2}).today_top, pinned.today_top);
    // Tabs on top: no line and no row.
    const PinnedDividerStack top = StackPinnedAndToday(50, 1, 6, false, kNewTab);
    CHECK_EQ(top.today_top, 50);
    CHECK_EQ(top.reserved, 0);
    // The words need room; the ink is quieter at rest and never with Increase Contrast.
    CHECK(NewTabRowShowsLabel(126));
    CHECK(!NewTabRowShowsLabel(40));
    CHECK(NewTabRowInkAlpha(false, false) < NewTabRowInkAlpha(true, false));
    CHECK_EQ(NewTabRowInkAlpha(false, true), 0xFF);
  }
  // The "Clear" on the line: centred on it, shown on hover alone, and only with Today's tabs to clear and room for it.
  {
    const ClearLineBand band = ClearLineBandFor(/*divider_top=*/100, /*divider_height=*/1);
    CHECK_EQ(band.height, kTodayClearBandHeight);
    CHECK_EQ(band.top + band.height / 2, 100);
    CHECK(TodayClearShown(true, true, 240));
    CHECK(!TodayClearShown(false, true, 240));   // not hovered: hidden
    CHECK(!TodayClearShown(true, false, 240));   // nothing to clear: hidden
    CHECK(!TodayClearShown(true, true, kTodayClearMinWidth - 1));  // a collapsed sidebar
    CHECK(TodayClearShown(true, true, kTodayClearMinWidth));
  }
  // The Snoozed section's "Wake All" follows the same rule: the pointer or the keyboard on the row, something asleep, room for the label,
  // the line and the button.
  {
    CHECK(WakeAllShown(true, false, 2, 240));
    CHECK(WakeAllShown(false, true, 2, 240));    // the keyboard on the header or on the button
    CHECK(WakeAllShown(true, true, 1, kWakeAllMinWidth));
    CHECK(!WakeAllShown(false, false, 2, 240));  // not hovered, no focus: hidden
    CHECK(!WakeAllShown(true, true, 0, 240));    // nothing asleep (the section is gone then, too)
    CHECK(!WakeAllShown(true, true, 2, kWakeAllMinWidth - 1));  // a narrow sidebar
    CHECK(kSnoozedDropRefusal == std::u16string_view(u"Can't snooze by dragging"));
  }
  std::cout << "PINNED_DIVIDER_POLICY_PASS\n";
}

namespace crescent {
HoverCardGate& SidebarHoverCards() {
  static HoverCardGate gate;
  return gate;
}
}  // namespace crescent

// Tab hover cards in the sidebar (crescent/sidebar_hover_cards.h): none while any drag goes on, and none from a hover after it until the pointer has
// really moved.
void SidebarHoverCardRules() {
  crescent::HoverCardGate gate;
  CHECK(gate.Allows(true));
  CHECK(gate.Allows(false));
  gate.DragBegan();
  CHECK(gate.dragging());
  CHECK(!gate.Allows(true));    // a hover
  CHECK(!gate.Allows(false));   // the keyboard too
  gate.PointerMoved(false);     // the pointer moving during the drag changes nothing
  CHECK(!gate.Allows(true));
  gate.DragEnded();
  CHECK(!gate.dragging());
  CHECK(!gate.Allows(true));    // rows slid under the still pointer: not a hover
  CHECK(gate.Allows(false));    // a focused row's card is not held
  gate.PointerMoved(true);      // a synthesized enter is not the pointer moving
  CHECK(!gate.Allows(true));
  gate.PointerMoved(false);
  CHECK(gate.Allows(true));
  // Drags nest: the card is held until the last one ends.
  gate.DragBegan();
  gate.DragBegan();
  gate.DragEnded();
  CHECK(!gate.Allows(false));
  gate.DragEnded();
  CHECK(!gate.Allows(true));
  gate.DragEnded();             // an end with no drag is ignored
  CHECK(!gate.dragging());
  gate.PointerMoved(false);
  CHECK(gate.Allows(true));
  // A new drag forgets the wait of the one before.
  gate.DragBegan();
  gate.DragEnded();
  gate.DragBegan();
  gate.DragEnded();
  CHECK(!gate.Allows(true));
  // The scope holds the process's gate for as long as it lives.
  {
    crescent::HoverCardDragScope scope;
    CHECK(crescent::SidebarHoverCards().dragging());
    CHECK(!crescent::SidebarHoverCards().Allows(false));
  }
  CHECK(!crescent::SidebarHoverCards().dragging());
  crescent::SidebarHoverCards().PointerMoved(false);
  CHECK(crescent::SidebarHoverCards().Allows(true));
  std::cout << "SIDEBAR_HOVER_CARDS_PASS\n";
}

// A look previewed in the theme editor goes through the one path a save uses (no per-window override), and the backdrop
// does not fade across a light/dark switch.
// The sidebar list does not scroll by itself after a removal or an unpin; choosing a tab still does (crescent/sidebar_reveal_policy.h).
void SidebarRevealPolicy() {
  CHECK(!crescent::RevealsActiveTab(true, /*removal=*/true, /*suppressed=*/false));   // closing the active Today tab, Clear
  CHECK(!crescent::RevealsActiveTab(true, /*removal=*/false, /*suppressed=*/true));   // the blank tab of an emptied Space
  CHECK(crescent::RevealsActiveTab(true, /*removal=*/false, /*suppressed=*/false));       // choosing a tab, keyboard, a new tab
  // The suppression covers the opening of the blank tab only: afterwards (selecting it again by keyboard) the tab is revealed as any other.
  CHECK(!crescent::SidebarRevealSuppressed());
  {
    const crescent::ScopedNoSidebarReveal opening;
    CHECK(crescent::SidebarRevealSuppressed());
    {
      const crescent::ScopedNoSidebarReveal nested;
      CHECK(crescent::SidebarRevealSuppressed());
    }
    CHECK(crescent::SidebarRevealSuppressed());
  }
  CHECK(!crescent::SidebarRevealSuppressed());
  CHECK(crescent::RevealsActiveTab(true, false, crescent::SidebarRevealSuppressed()));
  CHECK(crescent::RevealsActiveTab(false, true, true));                                   // the horizontal strip keeps Chromium's rule
  CHECK(!crescent::RevealsMovedRow(true, /*from_pinned=*/true, /*to_pinned=*/false));     // unpin
  CHECK(crescent::RevealsMovedRow(true, false, true));                                    // pin
  CHECK(crescent::RevealsMovedRow(true, false, false));                                   // moved within Today or a group
  CHECK(crescent::RevealsMovedRow(true, true, true));                                     // moved within the pins
  CHECK(crescent::RevealsMovedRow(false, true, false));
  // Unloading the active pin ("−", Close Tab on a pin) activates another tab, and the list keeps its place for that, as for a removal:
  // the activation is held in a ScopedNoSidebarReveal (TabStripModel::CloseWebContents); choosing the same tab afterwards still reveals it.
  {
    CHECK(crescent::RevealsActiveTab(true, /*removal=*/false, crescent::SidebarRevealSuppressed()));
    {
      const crescent::ScopedNoSidebarReveal unloading_pin;
      CHECK(!crescent::RevealsActiveTab(true, /*removal=*/false, crescent::SidebarRevealSuppressed()));
      CHECK(crescent::RevealsActiveTab(false, false, crescent::SidebarRevealSuppressed()));  // the horizontal strip is untouched
    }
    CHECK(crescent::RevealsActiveTab(true, false, crescent::SidebarRevealSuppressed()));
  }
  std::cout << "SIDEBAR_REVEAL_POLICY_PASS\n";
}

void PreviewLookPolicy() {
  using namespace crescent;
  // Which look is in effect: the held preview while there is one (and its Space exists), else the saved look; cancel
  // (no preview held) is the saved look again.
  CHECK(LookInEffect(/*preview_held=*/true, /*space_exists=*/true) == ShownLookSource::kPreview);
  CHECK(LookInEffect(false, true) == ShownLookSource::kSaved);
  CHECK(LookInEffect(true, false) == ShownLookSource::kSaved);  // The Space was removed meanwhile.
  CHECK(LookInEffect(false, false) == ShownLookSource::kSaved);
  // Another window coming to the front does not change the shown Space under a preview; it does otherwise.
  CHECK(!ActivationRecordsShownSpace(/*previewing=*/true));
  CHECK(ActivationRecordsShownSpace(false));
  // The backdrop fades only when light/dark stays, the size is the same and motion is allowed.
  CHECK(BackdropCrossfades(true, true, false, true, true));
  CHECK(BackdropCrossfades(true, true, false, false, false));
  CHECK(!BackdropCrossfades(true, true, false, true, false));  // Dark to light: at once.
  CHECK(!BackdropCrossfades(true, true, false, false, true));  // Light to dark: at once.
  CHECK(!BackdropCrossfades(true, true, true, true, true));    // Reduce Motion.
  CHECK(!BackdropCrossfades(true, false, false, true, true));  // A new size.
  CHECK(!BackdropCrossfades(false, true, false, true, true));  // The first paint.
  // Previews are held per editor (owner token): ending one never takes away another's, and needs no window.
  {
    PreviewHolds<std::string, std::string> holds;
    const PreviewOwner older = 1, newer = 2;
    holds.Begin("p", "s", older, "old look");
    CHECK(holds.HeldIn("p") && !holds.HeldIn("q"));
    holds.Begin("p", "s", newer, "new look");  // The newer editor previews the same Space.
    CHECK(*holds.Find("p", "s") == "new look");
    CHECK(!holds.End("p", "s", older));  // The older editor closes late: nothing of its own to end.
    CHECK(holds.Find("p", "s") && *holds.Find("p", "s") == "new look");
    CHECK(!holds.End("p", "other", newer));  // Another Space.
    CHECK(!holds.End("q", "s", newer));      // Another Profile.
    CHECK(holds.End("p", "s", newer));       // The holder ends it.
    CHECK(!holds.Find("p", "s") && !holds.HeldIn("p"));
    CHECK(!holds.End("p", "s", newer));      // Ending twice (a save, then the editor's destructor) does nothing.
    // A save or reset of the Space (no editor named) ends whoever's preview it is.
    holds.Begin("p", "s", newer, "look");
    CHECK(holds.End("p", "s", kAnyPreviewOwner) && !holds.HeldIn("p"));
    // Two Spaces, two Profiles: the last window of a Profile closing drops that Profile's previews only.
    holds.Begin("p", "a", older, "1");
    holds.Begin("p", "b", newer, "2");
    holds.Begin("q", "a", older, "3");
    CHECK(holds.DropProfile("p") && !holds.HeldIn("p") && holds.HeldIn("q"));
    CHECK(!holds.DropProfile("p"));  // Nothing left of it: its editor's late End is a no-op too.
    CHECK(!holds.End("p", "a", older) && holds.End("q", "a", older));
  }
  std::cout << "PREVIEW_LOOK_POLICY_PASS\n";
}

void SidebarRefreshPolicy() {
  using namespace crescent;
  // A title ticking in Today, a Favorite or a loose pin never makes the folders look again; a pin in an open folder in manual order
  // takes it in its row; one in a shut folder or under a sort rule (or below one) does look again.
  CHECK(!TabChangeLooksAtFolders(/*pinned=*/false, false, false, false));
  CHECK(!TabChangeLooksAtFolders(true, /*favorite=*/true, true, true));
  CHECK(!TabChangeLooksAtFolders(true, false, /*in_folder=*/false, true));
  CHECK(!TabChangeLooksAtFolders(true, false, true, /*folder_shut_or_ruled=*/false));
  CHECK(TabChangeLooksAtFolders(true, false, true, true));
  // A click on a pin in a shut folder, or leaving one: the folders look again (a shut folder keeps the tab in front in view); between
  // Today tabs, pins of open folders, or Today and a loose pin, they do not.
  CHECK(!SelectionLooksAtFolders(false, false));
  CHECK(SelectionLooksAtFolders(true, false));
  CHECK(SelectionLooksAtFolders(false, true));
  CHECK(SelectionLooksAtFolders(true, true));
  // A folder's key holds the text of a split view's pages and of every pin under a rule, and no single pin's in manual order.
  CHECK(BlockKeyHoldsRowText(/*split_view=*/true, false));
  CHECK(BlockKeyHoldsRowText(false, /*under_sort_rule=*/true));
  CHECK(!BlockKeyHoldsRowText(false, false));
  // The Space bar's row: made again for a change, a first build or a drag; left alone otherwise.
  CHECK(!SpaceRowRebuilds(/*forced=*/false, /*built=*/true, /*same_as_shown=*/true));
  CHECK(SpaceRowRebuilds(false, true, false));
  CHECK(SpaceRowRebuilds(false, false, true));
  CHECK(SpaceRowRebuilds(true, true, true));
  // A refresh waits during a restore, until the refresh after it.
  CHECK(SpaceRefreshWaits(/*restoring=*/true, /*restored_recently=*/false));
  CHECK(!SpaceRefreshWaits(true, true));
  CHECK(!SpaceRefreshWaits(false, false));
  // The Spaces page: the same cards with one changed make only that one again; another set or order, or a count that differs, makes the page.
  const std::vector<std::string> keys{"a/1", "a/2", "b/1"};
  auto plan = PlanCardRefresh(keys, keys, {"x", "y", "z"}, {"x", "y", "z"});
  CHECK(!plan.whole && plan.changed.empty());
  plan = PlanCardRefresh(keys, keys, {"x", "y", "z"}, {"x", "Y", "z"});
  CHECK(!plan.whole && plan.changed == std::vector<size_t>{1});
  plan = PlanCardRefresh(keys, keys, {"x", "y", "z"}, {"X", "y", "Z"});
  CHECK(!plan.whole && plan.changed == (std::vector<size_t>{0, 2}));
  CHECK(PlanCardRefresh(keys, {"a/1", "b/1", "a/2"}, {"x", "y", "z"}, {"x", "y", "z"}).whole);
  CHECK(PlanCardRefresh(keys, {"a/1", "a/2"}, {"x", "y", "z"}, {"x", "y"}).whole);
  CHECK(PlanCardRefresh(keys, keys, {"x", "y"}, {"x", "y", "z"}).whole);
  // The Profile chip gives its room to the Space's name on narrow cards.
  CHECK(SpaceCardChipCompact(kSpacesCardMin));
  CHECK(SpaceCardChipCompact(kSpacesCardChipCompactBelow - 1));
  CHECK(!SpaceCardChipCompact(kSpacesCardChipCompactBelow));
  CHECK(!SpaceCardChipCompact(kSpacesCardMax));
  // A tracked control belongs to the card whose key it names, not to one whose key merely starts the same.
  CHECK(SpaceCardOwnsKey("title:Default/s1", "Default/s1"));
  CHECK(SpaceCardOwnsKey("pin:Default/s1/ab#0", "Default/s1"));
  CHECK(SpaceCardOwnsKey("folder:Default/s1/f2", "Default/s1"));
  CHECK(!SpaceCardOwnsKey("title:Default/s12", "Default/s1"));
  CHECK(!SpaceCardOwnsKey("title:Default/s", "Default/s1"));
  CHECK(!SpaceCardOwnsKey("nocolon", "Default/s1"));
  std::cout << "SIDEBAR_REFRESH_POLICY_PASS\n";

  // A layout's proposals are kept for the sizes asked, until the layout is invalidated.
  struct FakeBound {
    bool bounded;
    int number;
    bool is_bounded() const { return bounded; }
    int value() const { return number; }
  };
  struct FakeBounds {
    FakeBound w, h;
    const FakeBound& width() const { return w; }
    const FakeBound& height() const { return h; }
  };
  {
    ProposalMemo<std::string> memo;
    int calculated = 0;
    auto ask = [&](FakeBounds b) {
      return memo.GetOrCalculate(ProposalKeyOf(b), [&] { ++calculated; return std::to_string(b.w.number) + "x" + std::to_string(b.h.number); });
    };
    const FakeBounds narrow{{true, 280}, {false, 0}}, tall{{true, 280}, {true, 900}}, unbounded{{false, 0}, {false, 0}};
    CHECK_EQ(ask(narrow), "280x0");
    CHECK_EQ(ask(narrow), "280x0");  // the second answer is kept
    CHECK_EQ(calculated, 1);
    ask(tall);
    ask(unbounded);
    ask(narrow);
    ask(tall);
    CHECK_EQ(calculated, 3);  // three different sizes, each calculated once
    CHECK(ProposalKeyOf(narrow) == (ProposalKey{280, kUnboundedProposal, 0}));
    CHECK(!(ProposalKeyOf(narrow, 2) == ProposalKeyOf(narrow, 8)));  // the row gap is part of the question
    CHECK(!(ProposalKeyOf(narrow) == ProposalKeyOf(tall)));
    CHECK(!(ProposalKeyOf(unbounded) == ProposalKeyOf(narrow)));
    memo.Clear();
    CHECK_EQ(memo.size(), 0u);
    ask(narrow);
    CHECK_EQ(calculated, 4);  // invalidated: asked again
    // Only the last eight are kept.
    for (int width = 1; width <= 12; ++width) ask({{true, width}, {false, 0}});
    CHECK_EQ(memo.size(), ProposalMemo<std::string>::kCapacity);
    calculated = 0;
    ask({{true, 12}, {false, 0}});
    CHECK_EQ(calculated, 0);
    ask({{true, 1}, {false, 0}});
    CHECK_EQ(calculated, 1);
    // A layout that is invalidated while it calculates keeps nothing of that calculation.
    ProposalMemo<int> reentrant;
    int runs = 0;
    auto invalidated = [&] { return reentrant.GetOrCalculate({3, 4, 0}, [&] { ++runs; reentrant.Clear(); return 7; }); };
    CHECK_EQ(invalidated(), 7);
    CHECK_EQ(invalidated(), 7);
    CHECK_EQ(runs, 2);
    CHECK_EQ(reentrant.size(), 0u);
    std::cout << "PROPOSAL_MEMO_PASS\n";
  }
}

// Renaming a tab in its row: when a click starts it, and what saving does.
void RowRename() {
  crescent::RowPress press;
  press.left_only = true;
  press.click_count = 2;
  CHECK(crescent::PressStartsRename(press));
  auto changed = [&](auto edit) { crescent::RowPress p = press; edit(p); return crescent::PressStartsRename(p); };
  CHECK(!changed([](crescent::RowPress& p) { p.click_count = 1; }));  // the first click only selects
  CHECK(!changed([](crescent::RowPress& p) { p.click_count = 3; }));
  CHECK(!changed([](crescent::RowPress& p) { p.left_only = false; }));
  CHECK(!changed([](crescent::RowPress& p) { p.modifier = true; }));  // selecting several rows
  CHECK(!changed([](crescent::RowPress& p) { p.vertical = false; }));  // tabs on top
  CHECK(!changed([](crescent::RowPress& p) { p.favorite = true; }));  // a tile has no title
  CHECK(!changed([](crescent::RowPress& p) { p.in_split = true; }));
  CHECK(crescent::ReleaseStartsRename(true, true, false));
  CHECK(!crescent::ReleaseStartsRename(true, true, true));
  CHECK(!crescent::ReleaseStartsRename(true, false, false));
  CHECK(!crescent::ReleaseStartsRename(false, true, false));

  CHECK(crescent::CleanRowName(u"  Docs \t\n for me  ") == u"Docs    for me");
  CHECK(crescent::CleanRowName(u"   ").empty());
  CHECK(crescent::CleanRowName(u"😀 Plans") == u"😀 Plans");
  std::u16string long_name(255, u'a');
  long_name += u"😀";  // the emoji's two units pass the limit: it goes whole
  CHECK_EQ(crescent::CleanRowName(long_name).size(), size_t{255});
  CHECK_EQ(crescent::CleanRowName(std::u16string(300, u'b')).size(), crescent::kMaxRowName);

  // Saving: unchanged text changes nothing (a page with no name keeps its title), a new text is the name, an empty one takes the name away.
  CHECK(!crescent::RowRenameFor(u"Page title", u"Page title", u"").change);
  CHECK(!crescent::RowRenameFor(u" Page title ", u"Page title", u"").change);
  CHECK(!crescent::RowRenameFor(u"Work", u"Work", u"Work").change);
  auto renamed = crescent::RowRenameFor(u"Work", u"Page title", u"");
  CHECK(renamed.change && renamed.name == u"Work");
  auto cleared = crescent::RowRenameFor(u"", u"Work", u"Work");
  CHECK(cleared.change && cleared.name.empty());
  CHECK(!crescent::RowRenameFor(u"", u"Page title", u"").change);  // there is no name to take away
  CHECK(crescent::RowRenameFor(u"x", u"", u"").change);  // an untitled page

  // A new folder's field: what is typed is its name, and nothing (or blanks) is none: it keeps "New Folder".
  CHECK(std::u16string(crescent::kNewFolderName) == u"New Folder");
  CHECK(crescent::CleanRowName(u"").empty() && crescent::CleanRowName(u" \t ").empty());
  CHECK(crescent::CleanRowName(u" Trips ") == u"Trips");
  CHECK(crescent::CleanRowName(std::u16string(300, u'x')).size() == crescent::kMaxRowName);

  // The row's own start of the title stays outside the field.
  CHECK(crescent::RowTitlePrefix(u"/ Docs", u"Docs") == u"/ ");
  CHECK(crescent::RowTitlePrefix(u"😀 Docs", u"Docs") == u"😀 ");
  CHECK(crescent::RowTitlePrefix(u"Docs", u"Docs").empty());
  CHECK(crescent::RowTitlePrefix(u"Loading", u"Docs").empty());
  CHECK(crescent::RowTitlePrefix(u"Docs", u"").empty());
  std::cout << "ROW_RENAME_PASS\n";
}

int main() {
  // Link routing canonicalizes international hosts (IDNA needs ICU data).
  CHECK(base::i18n::InitializeICU());
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  CollapsedFolders();
  HoverIntent();
  RowRename();
  FloatingSidebar();
  SidebarOutline();
  VisibleBand();
  SpacePager();
  SpacePictures();
  SpaceDrag();
  SpaceCardFooter();
  SpacesBoardRows();
  SpacesTodayCard();
  SpacesSnoozedCard();
  SpaceRowOrder();
  SpaceRowShared();
  SpacesPageWidth();
  SidebarRefreshPolicy();
  SidebarHoverCardRules();
  SpaceSlide();
  DropZones();
  RowJoins();
  JoinPlaces();
  DragSourcePlaces();
  RowDrops();
  SplitRowMoves();
  SplitCloses();
  SidebarKeys();
  SplitRejoins();
  TabsLeftTipRules();
  StickyHeader();
  Peek();
  TabSwitcher();
  BulkTabs();
  MissionControlPile();
  QuickWindow();
  LinkRouting();
  SplitLayout();
  SplitHandle();
  NowPlaying();
  SidebarCardLooks();
  PlayingNoteRules();
  RowCard();
  StartPage();
  SubtleScroll();
  AccessibilityTheme();
  PageCapture();
  UserFileSave();
  DownloadNames();
  DownloadFilterPolicy();
  WindowPins();
  WindowPinsSync();
  PeekSizeAndDim();
  QuickWindowSiteSpaces();
  QuickWindowIdleAndHotkey();
  SwitcherPreviews();
  BulkArchive();
  MoveToPolicy();
  SnoozePolicy();
  FolderSortPolicy();
  LiveFeeds();
  SpaceCreatePolicy();
  ProfileRowAndDraftPolicy();
  SpaceDeletePolicy();
  SyncStatusPolicy();
  HubPresenceRead();
  SplitRowTextPolicy();
  DownloadIndicator();
  DownloadRingRules();
  DownloadWarningMarks();
  DownloadCornerStays();
  SidebarDownloadsList();
  PinnedDividerPolicy();
  PreviewLookPolicy();
  SidebarRevealPolicy();
  return 0;
}
