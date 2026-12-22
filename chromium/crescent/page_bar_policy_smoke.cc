// Copyright 2026 Crescent Authors. MIT License.
// The page bars' pure rules: which windows have them, what a bar shows as its
// page narrows (with nothing over anything else), how it writes and shortens an
// address (spoofing cases included), when it says its page is recording or
// shared, the split button's menu, where a split's bars start and the room the
// window buttons take.
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "crescent/theme_test_support.h"
#include "base/at_exit.h"
#include "base/check.h"
#include "base/check_op.h"
#include "base/i18n/icu_util.h"
#include "crescent/page_bar_policy.h"
#include "crescent/start_page_policy.h"

namespace {

using namespace crescent;  // A test of this header's names.

void BlankContrast() {
  double minimum_label = 21.0, minimum_icon = 21.0;
  auto check = [&](const ThemeSettings& settings, bool system_dark) {
    const ThemeTokens theme = ResolveTheme(settings, system_dark);
    const auto adjusted = AdjustThemeForAccessibility(theme, false, true);
    const auto look = StartPageLookFor(adjusted, adjusted.accent);
    const auto ink = BlankPageBarInkFor(adjusted, look);
    const double label_ratio = themecolor::Contrast(ink.label, look.top);
    const double icon_ratio = themecolor::Contrast(ink.icon, look.top);
    CHECK_GE(label_ratio, 4.5) << settings.theme.id;
    CHECK_GE(icon_ratio, 3.0) << settings.theme.id;
    minimum_label = std::min(minimum_label, label_ratio);
    minimum_icon = std::min(minimum_icon, icon_ratio);
    const auto regular = StartPageLookFor(theme, theme.accent);
    const auto quiet = BlankPageBarInkFor(theme, regular);
    CHECK_EQ(quiet.label, themecolor::Mix(regular.top, regular.text, 0.62));
    CHECK_EQ(quiet.icon, themecolor::Mix(regular.top, regular.text, 0.48));
  };
  for (Theme theme : kAllThemes) {
    for (bool dark : {false, true}) check(ThemeSettings{.theme = theme}, dark);
  }
  check(ThemeSettings{.theme = Theme::kAfterglow,
                      .custom1 = PrismRGB(0xd5, 0xed, 0xbf),
                      .custom2 = PrismRGB(0xee, 0xe5, 0xfe),
                      .chosen_scheme = ThemeScheme::kLight, .space_look = true}, false);
  std::cout << "PAGE_BAR_BLANK_CONTRAST_PASS minimum label " << minimum_label
            << ", minimum icon " << minimum_icon << '\n';
}

void Windows() {
  CHECK(WindowUsesPageBars(true, false, false));
  CHECK(!WindowUsesPageBars(false, false, false));  // Popup, app, DevTools, Quick Window.
  CHECK(!WindowUsesPageBars(true, true, false));    // Video or element full screen.
  CHECK(!WindowUsesPageBars(true, false, true));    // Kiosk.
  CHECK_EQ(PageBarHeaderHeight(8), 52);
  CHECK_EQ(PageBarHeaderHeight(0), 36);  // Page frame edge to edge.
  CHECK_EQ(PageBarHeaderHeight(-3), 36);
  // A split's first bar starts where a single page's does, level with the
  // window buttons: the split's margin leaves room for its panes' own border.
  for (int inset : {kPageBarSplitPaneBorder, 6, 8}) {
    CHECK_EQ(PageBarTop(inset, /*split=*/true), PageBarTop(inset, /*split=*/false));
    CHECK_EQ(PageBarSplitTopMargin(inset) + kPageBarSplitPaneBorder, inset);
  }
  CHECK_EQ(PageBarSplitTopMargin(8), 3);
  // Edge to edge, a split's pane border lies above its bar: the buttons follow it down.
  CHECK_EQ(PageBarSplitTopMargin(0), 0);
  CHECK_EQ(PageBarTop(0, false), 0);
  CHECK_EQ(PageBarTop(0, true), kPageBarSplitPaneBorder);
  CHECK_EQ(PageBarHeaderHeight(PageBarTop(0, true)), 46);
  std::cout << "PAGE_BAR_WINDOWS_PASS\n";
}

PageBarPlan At(int width, PageBarRequest r = {}) {
  r.width = width;
  return PlanPageBar(r);
}

void Tiers() {
  const PageBarPlan wide = At(900, {.closable = true, .icons = 2});
  CHECK(wide.back && wide.forward && wide.reload && wide.link && wide.address && wide.icons);
  CHECK(wide.site && wide.split_button && wide.close && !wide.warning && !wide.quote && !wide.toggle);
  CHECK(!At(900).close);  // Not split: no close button.
  // Page-action icons leave first, then the link icon.
  CHECK(!At(249, {.icons = 2}).icons && At(249).link);
  CHECK(At(300, {.icons = 2}).icons);
  CHECK(!At(260, {.icons = 3}).icons);  // Three icons would leave no address.
  CHECK(!At(234).link && At(235).link);
  CHECK(!At(224).forward && At(225).forward && At(224).reload);
  CHECK(!At(194).reload && At(195).reload && At(194).back);
  CHECK(!At(164).split_button && At(165).split_button);
  CHECK(!At(149, {.closable = true}).close && At(150, {.closable = true}).close);
  CHECK(!At(134).back && At(135).back);
  CHECK(!At(99).address && At(100).address);
  // At any width the site button stays; at 40 it is all there is.
  const PageBarPlan tiny = At(40, {.closable = true, .icons = 4});
  CHECK(tiny.site && !tiny.back && !tiny.forward && !tiny.reload && !tiny.link && !tiny.address &&
        !tiny.split_button && !tiny.close && !tiny.icons);

  // A warning never goes; its words go first, and there is no link icon with it.
  for (int width : {40, 120, 250, 299, 300, 900}) {
    const PageBarPlan warned = At(width, {.warning = true});
    CHECK(warned.warning);
    CHECK(!warned.link);
    CHECK_EQ(warned.warning_text, width >= 300);
  }

  // Stop for a script never goes; in a narrow bar its words do, and at the last "Stop" itself, which leaves its icon.
  const PageBarRequest scripted{.script_width = 220, .stop_width = 46};
  for (int width : {40, 120, 250, 469, 470, 900}) {
    const PageBarPlan held = At(width, scripted);
    CHECK(held.script);
    CHECK_EQ(held.script_text, width >= 470);
  }
  CHECK(!At(900).script);
  CHECK(!At(83, scripted).script_word && At(84, scripted).script_word && At(83, scripted).site);
  // At a split pane's least, Stop, the security warning and the capture icon lie side by side.
  const PageBarRequest crowded_script{.width = kPageBarPaneFloor - 2 * kPageBarSplitPaneBorder,
                                      .script_width = 220,
                                      .stop_width = 46,
                                      .warning = true,
                                      .capture = true};
  const PageBarPlan side_by_side = PlanPageBar(crowded_script);
  CHECK(side_by_side.script && !side_by_side.script_text && !side_by_side.script_word && side_by_side.warning && side_by_side.capture);
  CHECK(PageBarFits(crowded_script, side_by_side));
  // Its room comes out of what the other parts have.
  CHECK(At(280).back && !At(180, scripted).back && At(181, scripted).back);

  // Copy Quote is temporary and outranks Forward and Reload.
  CHECK(At(240, {.quote = true}).quote && !At(240, {.quote = true}).forward && At(240).forward);
  CHECK(At(215, {.quote = true}).quote && !At(215, {.quote = true}).reload && At(215).reload);
  CHECK(At(135, {.quote = true}).quote && !At(134, {.quote = true}).quote);

  // The toggle shows while it fits beside the page controls button; the window
  // buttons and it take width from the rest.
  CHECK(At(70, {.toggle = true}).toggle);
  CHECK(!At(60, {.toggle = true}).toggle && At(60, {.toggle = true}).site);
  CHECK(!At(300, {.leading = 80, .toggle = true}).link);  // 300 - 80 - 30 = 190.
  CHECK(!At(300, {.leading = 80, .toggle = true}).reload);
  CHECK(At(300, {.leading = 80, .toggle = true}).back);

  // "Private" keeps its words while there is room, then only its icon.
  CHECK(At(500, {.private_width = 80}).private_text);
  CHECK(At(320, {.private_width = 80}).private_label && !At(320, {.private_width = 80}).private_text);
  CHECK(At(90, {.private_width = 80}).private_label);  // It never vanishes from a bar that holds anything.

  // Room for the domain: buttons leave in order; close, the site button, a
  // warning and Copy Quote stay.
  PageBarPlan roomy = At(400, {.closable = true, .quote = true});
  CHECK(GivePageAddressRoom(roomy) && !roomy.link && roomy.forward);
  CHECK(GivePageAddressRoom(roomy) && !roomy.forward && roomy.reload);
  CHECK(GivePageAddressRoom(roomy) && !roomy.reload && roomy.split_button);
  CHECK(GivePageAddressRoom(roomy) && !roomy.split_button && roomy.back);
  CHECK(GivePageAddressRoom(roomy) && !roomy.back);
  CHECK(!GivePageAddressRoom(roomy) && roomy.close && roomy.site && roomy.quote && roomy.address);
  PageBarPlan insecure = At(220, {.closable = true, .warning = true});
  while (GivePageAddressRoom(insecure)) {}
  CHECK(insecure.warning && insecure.close && insecure.site);
  std::cout << "PAGE_BAR_TIERS_PASS\n";
}

// As the bar reads a page: its host from PageBarHostURL, formatted by PageBarHost.
PageAddress Address(const char* url, bool blank = false) {
  const GURL page(url);
  return PageBarAddress(page, PageBarHost(PageBarHostURL(page)), blank);
}

// The blocking shield (content_blocking_policy.h): one more button before the site button, which leaves after the page's icons and before Forward and Reload, and which
// the plan never lets lie over anything.
void Shield() {
  // None unless asked for.
  CHECK(!At(900).shield && At(900, {.shield = true}).shield);
  // It takes one button's room: the bar uses a slot more, and the same plan without it uses less.
  PageBarRequest r;
  r.width = 900;
  r.shield = true;
  PageBarPlan with = PlanPageBar(r);
  r.shield = false;
  PageBarPlan without = PlanPageBar(r);
  CHECK_EQ(PageBarUsedWidth(r, with) - PageBarUsedWidth(r, without), kPageBarButton + kPageBarGap);
  // Where it leaves.
  CHECK(At(kPageBarShieldWidth, {.shield = true}).shield && !At(kPageBarShieldWidth - 1, {.shield = true}).shield);
  // The page's icons go first (250 wide), the shield before Forward (225) and Reload (195) leave.
  CHECK(!At(249, {.shield = true, .icons = 2}).icons && At(249, {.shield = true, .icons = 2}).shield);
  CHECK(At(kPageBarForwardWidth, {.shield = true}).forward && !At(kPageBarShieldWidth - 1, {.shield = true}).shield && At(kPageBarShieldWidth - 1, {.shield = true}).reload);
  // The shield gives way to the domain, after the link icon and before Forward.
  PageBarPlan plan = At(400, {.shield = true});
  CHECK(plan.shield && plan.link && plan.forward);
  CHECK(GivePageAddressRoom(plan) && !plan.link && plan.shield);
  CHECK(GivePageAddressRoom(plan) && !plan.shield && plan.forward);
  // (Fitting, below, runs every combination with it and without it: nothing lies over anything else.)
  std::cout << "PAGE_BAR_SHIELD_PASS\n";
}

void SuperBoost() {
  // None unless asked for.
  CHECK(!At(900).superboost && At(900, {.superboost = true}).superboost);
  // It takes one button's room, beside the shield's own.
  PageBarRequest r;
  r.width = 900;
  r.shield = true;
  r.superboost = true;
  PageBarPlan with = PlanPageBar(r);
  CHECK(with.shield && with.superboost);
  r.superboost = false;
  PageBarPlan without = PlanPageBar(r);
  CHECK_EQ(PageBarUsedWidth(r, with) - PageBarUsedWidth(r, without), kPageBarButton + kPageBarGap);
  // Where it leaves: before the shield.
  CHECK(At(kPageBarSuperBoostWidth, {.superboost = true}).superboost && !At(kPageBarSuperBoostWidth - 1, {.superboost = true}).superboost);
  CHECK(At(kPageBarSuperBoostWidth - 1, {.shield = true, .superboost = true}).shield);
  CHECK(!At(249, {.superboost = true, .icons = 2}).icons && At(249, {.superboost = true, .icons = 2}).superboost);
  // It gives way to the domain after the link icon and before the shield.
  PageBarPlan plan = At(400, {.shield = true, .superboost = true});
  CHECK(plan.superboost && plan.shield && plan.link);
  CHECK(GivePageAddressRoom(plan) && !plan.link && plan.superboost);
  CHECK(GivePageAddressRoom(plan) && !plan.superboost && plan.shield);
  // (Fitting, below, runs every combination with it and without it.)
  std::cout << "PAGE_BAR_SUPERBOOST_PASS\n";
}

void Addresses() {
  CHECK(Address("https://www.example.org/path?private=secret#fragment").label == u"example.org");
  CHECK(Address("https://www.example.org/").is_host);
  CHECK(Address("https://www2.example.org/").label == u"www2.example.org");
  CHECK(Address("https://www.com/").label == u"www.com");  // A domain, not a prefix.
  // Where "www." is part of the registered domain it stays: github.io hands out
  // www.github.io as a site of its own. A name with no registered domain stays too.
  CHECK(Address("https://www.github.io/").label == u"www.github.io");
  CHECK(Address("https://www.reader.github.io/").label == u"reader.github.io");
  CHECK(Address("https://www.co.uk/").label == u"www.co.uk");
  CHECK(Address("http://www.intranet/").label == u"www.intranet");
  // Never the path, query, user name or password, whatever the host text says.
  const PageAddress credentials =
      Address("https://bank.example:hunter2@evil.example/login?next=https://bank.example");
  CHECK(credentials.label == u"evil.example");
  // Pages without a site read as what they are.
  CHECK(Address("data:text/html,<title>bank.example</title>").label == u"Data page");
  CHECK(!Address("data:text/html,x").is_host);
  CHECK(Address("file:///private/tmp/bank.example/index.html").label == u"Local file");
  CHECK(Address("view-source:https://example.org/").label == u"View source");
  CHECK(Address("chrome-extension://aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/popup.html").label == u"Extension page");
  CHECK(Address("chrome://settings/downloads").label == u"chrome://settings");
  CHECK(Address("devtools://devtools/bundled/devtools_app.html").label == u"devtools://devtools");
  // A page in the browser's untrusted WebUI says so: it is not a chrome:// page, and reads differently from one
  // of the same name (the label is also its tooltip and its accessible name).
  CHECK(Address("chrome-untrusted://terminal/html/terminal.html").label == u"chrome-untrusted://terminal");
  CHECK(Address("chrome-untrusted://terminal/").label != Address("chrome://terminal/").label);
  CHECK(Address("chrome-untrusted://settings/").label == u"chrome-untrusted://settings");
  CHECK(!Address("chrome-untrusted://terminal/").is_host);
  // A blob: page is named by the web origin that made it, shortened as any host.
  CHECK(Address("blob:https://www.example.org/0b5c1d4e").label == u"example.org");
  CHECK(Address("blob:https://example.org/0b5c1d4e").is_host);
  CHECK(Address("blob:http://127.0.0.1:8000/0b5c1d4e").label == u"127.0.0.1");
  CHECK(Address("blob:https://bank.example@evil.example/0b5c1d4e").label == u"evil.example");
  CHECK(Address("blob:null/0b5c1d4e").label == u"Blob page");
  CHECK(!Address("blob:null/0b5c1d4e").is_host);
  CHECK(Address("blob:chrome-extension://aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/0b5c").label == u"Blob page");
  CHECK(!PageBarHostURL(GURL("blob:null/0b5c1d4e")).has_host());
  // A new tab, the Start Page and a blank pane Crescent opened ask for an address.
  CHECK(Address("chrome://newtab/").label == kPageAddressPlaceholder);
  CHECK(Address("chrome://crescent-start/").label == kPageAddressPlaceholder);
  CHECK(Address("about:blank", true).label == kPageAddressPlaceholder);
  CHECK(Address("", true).label == kPageAddressPlaceholder);
  // A page that opens a window and writes a look-alike on it is not one: an empty
  // address (before anything loads) and about:blank say what they are.
  CHECK(Address("about:blank").label == u"about:blank");
  CHECK(Address("about:blank#start").label == u"about:blank");
  CHECK(Address("").label == u"about:blank");
  // The mark of a pane Crescent opened lasts only through the browser's own blank navigation.
  CHECK(KeepsBlankPaneMark(GURL("about:blank"), /*renderer_initiated=*/false));
  CHECK(!KeepsBlankPaneMark(GURL("about:blank"), true));
  CHECK(!KeepsBlankPaneMark(GURL("https://example.org/"), false));
  CHECK(!KeepsBlankPaneMark(GURL("javascript:void(0)"), true));
  // A host the formatter keeps encoded (a look-alike name) stays so; a safe one reads as written.
  CHECK(Address("https://xn--80ak6aa92e.com/").label == u"xn--80ak6aa92e.com");
  CHECK(Address("https://www.xn--bcher-kva.de/").label == u"b\u00fccher.de");
  std::cout << "PAGE_BAR_ADDRESS_PASS\n";
}

void Captures() {
  using tabs::TabAlert;
  for (TabAlert alert : {TabAlert::kMediaRecording, TabAlert::kAudioRecording, TabAlert::kVideoRecording,
                         TabAlert::kTabCapturing, TabAlert::kDesktopCapturing}) {
    CHECK(IsPageCaptureAlert(alert));
    CHECK(PageBarNeedsCaptureIcon(alert, /*camera_icon_shown=*/false));
  }
  for (TabAlert alert : {TabAlert::kAudioPlaying, TabAlert::kAudioMuting, TabAlert::kBluetoothConnected,
                         TabAlert::kUsbConnected, TabAlert::kPipPlaying}) {
    CHECK(!IsPageCaptureAlert(alert));
    CHECK(!PageBarNeedsCaptureIcon(alert, false));
  }
  CHECK(!PageBarNeedsCaptureIcon(std::nullopt, false));
  // Where the camera and microphone icon shows it says the same; sharing still needs its own.
  CHECK(!PageBarNeedsCaptureIcon(TabAlert::kMediaRecording, true));
  CHECK(!PageBarNeedsCaptureIcon(TabAlert::kAudioRecording, true));
  CHECK(PageBarNeedsCaptureIcon(TabAlert::kTabCapturing, true));
  CHECK(PageBarNeedsCaptureIcon(TabAlert::kDesktopCapturing, true));
  // The icon never leaves a bar, however narrow, except to keep a security
  // warning clear of the window buttons in a bar too narrow for both.
  for (int width : {0, 40, 100, 300, 900}) CHECK(At(width, {.capture = true}).capture);
  CHECK(!At(900).capture);
  CHECK(At(70 + kPageBarButton + kPageBarGap, {.warning = true, .capture = true}).capture);
  const PageBarPlan extreme = At(90, {.leading = 60, .warning = true, .capture = true});
  CHECK(extreme.warning && !extreme.capture && !extreme.site);
  std::cout << "PAGE_BAR_CAPTURE_PASS\n";
}

// Nothing lies over anything else, in any state, at every width that holds what
// stays longest: the window buttons' room, a security warning, the capture icon
// and "Private".
void Fitting() {
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  int plans = 0;
  for (int state = 0; state < (1 << 11); ++state) {
    for (int width = 0; width <= 700; ++width) {
      PageBarRequest r;
      r.width = width;
      r.leading = state & 1 ? 77 : 0;
      r.closable = state & 2;
      r.toggle = state & 4;
      r.private_width = state & 8 ? 80 : 0;
      r.quote = state & 16;
      r.warning = state & 32;
      r.capture = state & 64;
      r.icons = state & 128 ? 3 : 0;
      r.icons_width = state & 128 ? 150 : 0;  // Wider than three buttons: an icon with words.
      r.shield = state & 256;                 // The blocking shield.
      r.superboost = state & 1024;            // The SuperBoost button.
      r.script_width = state & 512 ? 220 : 0;  // A script holds the page.
      r.stop_width = state & 512 ? 46 : 0;
      PageBarPlan plan = PlanPageBar(r);
      CHECK_EQ(plan.warning, r.warning);
      if (!r.warning) CHECK_EQ(plan.capture, r.capture);
      const int kept = 2 * kPageBarPadding + r.leading + (r.warning ? kSlot + kPageBarGap : 0) +
                       (r.capture ? kSlot : 0) + (r.private_width ? kSlot : 0) + (r.script_width ? kSlot : 0);
      if (width < kept) continue;
      ++plans;
      CHECK(PageBarFits(r, plan));
      CHECK_EQ(plan.capture, r.capture);
      CHECK_EQ(plan.private_label, r.private_width > 0);
      CHECK_EQ(plan.script, r.script_width > 0);
      while (GivePageAddressRoom(plan)) CHECK(PageBarFits(r, plan));
    }
  }
  CHECK_GT(plans, 100000);
  // Icons with long words leave before they push anything under the warning.
  const PageBarPlan crowded = At(320, {.warning = true, .icons = 2, .icons_width = 260});
  CHECK(crowded.warning && !crowded.icons && crowded.site);
  // The leading pane's need holds all its bar can't give up, beside the page controls button; with
  // nothing at its leading end it is any pane's.
  CHECK_EQ(PageBarFirstPaneNeed(0, false, false), kPageBarPaneEssential);
  CHECK_EQ(PageBarFirstPaneNeed(77, true, false), 187);
  CHECK_EQ(PageBarFirstPaneNeed(77, true, true), 217);
  for (int room : {0, 40, 77}) {
    for (bool toggle : {false, true}) {
      for (bool private_window : {false, true}) {
        // The bar is the pane less its border on each side.
        const int bar = PageBarFirstPaneNeed(room, toggle, private_window) - 2 * kPageBarSplitPaneBorder;
        const PageBarRequest r{.width = bar, .leading = room, .closable = true, .toggle = toggle,
                               .private_width = private_window ? 80 : 0, .warning = true};
        const PageBarPlan plan = PlanPageBar(r);
        CHECK(plan.warning && plan.site && plan.toggle == toggle && plan.private_label == private_window);
        CHECK(PageBarFits(r, plan));
      }
    }
  }
  // Another pane at its least still has room for the warning and the page controls button.
  const PageBarPlan least = At(kPageBarPaneEssential - 2 * kPageBarSplitPaneBorder, {.closable = true, .warning = true});
  CHECK(least.warning && least.site);
  std::cout << "PAGE_BAR_FITTING_PASS\n";
}

// Seven pixels a character, as a stand-in for a font.
int Width(std::u16string_view text) { return static_cast<int>(text.size()) * 7; }

void Shortening() {
  const PageAddress long_host{u"accounts.google.com.sign-in.attacker.example", true};
  CHECK_EQ(PageAddressKeep(long_host.label, 2), std::u16string(u"attacker.example").size());
  CHECK_EQ(PageAddressKeep(u"example.org", 2), std::u16string(u"example.org").size());
  CHECK_EQ(PageAddressKeep(u"localhost", 2), std::u16string(u"localhost").size());
  CHECK_EQ(PageAddressKeep(u"127.0.0.1", 0), std::u16string(u"127.0.0.1").size());
  CHECK_EQ(PageAddressKeep(u"a.b.co.uk", 3), std::u16string(u"b.co.uk").size());
  const size_t keep = PageAddressKeep(long_host.label, 2);
  CHECK(FitPageAddress(long_host, keep, 1000, Width) == long_host.label);
  // Shortened from the start only: whatever shows ends in the real domain, and
  // never starts with the look-alike prefix.
  for (int available = 0; available < Width(long_host.label); ++available) {
    const std::u16string shown = FitPageAddress(long_host, keep, available, Width);
    if (shown.empty()) {
      CHECK_LT(available, Width(u"…attacker.example"));
      continue;
    }
    CHECK(shown.starts_with(u"…"));
    CHECK(shown.ends_with(u"attacker.example"));
    CHECK_LE(Width(shown), available);
  }
  CHECK(FitPageAddress(long_host, keep, Width(u"…attacker.example"), Width) == u"…attacker.example");
  // A host that is all domain hides rather than lose a letter of it.
  const PageAddress plain{u"averyveryverylongname.example", true};
  CHECK(FitPageAddress(plain, plain.label.size(), 100, Width).empty());
  // Words that are not a host never appear half.
  CHECK(FitPageAddress({u"Local file", false}, 10, 20, Width).empty());
  CHECK(FitPageAddress({u"Local file", false}, 10, 200, Width) == u"Local file");
  CHECK(FitPageAddress({}, 0, 200, Width).empty());
  // A character outside the basic plane is never cut in half.
  const PageAddress pairs{u"\U0001F600\U0001F600\U0001F600.attacker.example", true};
  for (int available = Width(u"…attacker.example"); available < Width(pairs.label); ++available) {
    const std::u16string shown = FitPageAddress(pairs, PageAddressKeep(pairs.label, 2), available, Width);
    CHECK_GE(shown.size(), 2u);
    CHECK(!(shown[1] >= 0xDC00 && shown[1] <= 0xDFFF));
  }
  std::cout << "PAGE_BAR_SHORTENING_PASS\n";
}

void Placement() {
  // Centred on the bar while the buttons leave room there.
  CHECK_EQ(PlacePageAddress(800, 100, 700, 200).x, 300);
  CHECK_EQ(PlacePageAddress(800, 100, 700, 200).width, 200);
  // Off centre before it is shortened.
  CHECK_EQ(PlacePageAddress(400, 180, 380, 150).x, 180);
  CHECK_EQ(PlacePageAddress(400, 180, 380, 150).width, 150);
  CHECK_EQ(PlacePageAddress(400, 20, 240, 150).x, 90);
  // Wider than the room: the room, from its start.
  CHECK_EQ(PlacePageAddress(300, 100, 200, 180).width, 100);
  CHECK_EQ(PlacePageAddress(300, 100, 200, 180).x, 100);
  CHECK_EQ(PlacePageAddress(100, 90, 60, 50).width, 0);
  // No bar shows a download icon: the multiple-downloads permission is in Page
  // Controls; the other site settings keep their icons.
  using toolbar_ui_api::mojom::ContentSettingImageType;
  CHECK(!PageBarShowsContentSetting(ContentSettingImageType::kAutomaticDownloads));
  for (const auto shown : {ContentSettingImageType::kPopups, ContentSettingImageType::kMediaStream,
                           ContentSettingImageType::kCookies, ContentSettingImageType::kNotifications}) {
    CHECK(PageBarShowsContentSetting(shown));
  }
  std::cout << "PAGE_BAR_PLACEMENT_PASS\n";
}

void Names() {
  CHECK(PageBarAccessibleName(1, 1) == u"Page toolbar");
  CHECK(PageBarAccessibleName(2, 3) == u"Page toolbar, view 2 of 3");
  CHECK(PageBarAccessibleName(10, 12) == u"Page toolbar, view 10 of 12");
  CHECK(PageAddressAccessibleName(u"example.org", PageWarning::kNone) == u"Address, example.org");
  CHECK(PageAddressAccessibleName(u"example.org", PageWarning::kNotSecure) == u"Address, example.org, Not secure");
  CHECK(PageAddressAccessibleName(u"example.org", PageWarning::kDangerous) == u"Address, example.org, Dangerous");
  CHECK(PageAddressAccessibleName(u"example.org", PageWarning::kBroken) == u"Address, example.org, Not secure");
  CHECK(std::u16string(PageWarningText(PageWarning::kNone)).empty());
  // The page controls button says what its dot shows waits in the panel, and the
  // address where the bar has no room for it.
  CHECK(PageControlsName(u"", {}) == u"Page Controls");
  CHECK(PageControlsName(u"", {u"Multiple downloads blocked"}) == u"Page Controls, Multiple downloads blocked");
  CHECK(PageControlsName(PageAddressAccessibleName(u"example.org", PageWarning::kNone), {}) ==
        u"Page Controls, Address, example.org");
  CHECK(PageControlsName(u"Address, example.org", {u"Pop-ups blocked", u"", u"Multiple downloads blocked"}) ==
        u"Page Controls, Address, example.org, Pop-ups blocked, Multiple downloads blocked");
  std::cout << "PAGE_BAR_NAMES_PASS\n";
}

std::vector<std::u16string> Labels(const std::vector<PageSplitItem>& menu) {
  std::vector<std::u16string> labels;
  for (const auto& item : menu)
    labels.emplace_back(item.action == PageSplitAction::kSeparator ? u"-" : item.label);
  return labels;
}
const PageSplitItem* Find(const std::vector<PageSplitItem>& menu, PageSplitAction action) {
  const auto it = std::ranges::find(menu, action, &PageSplitItem::action);
  return it == menu.end() ? nullptr : &*it;
}

void SplitMenu() {
  // Not split: add a page on either side, and nothing on a pin.
  auto single = PageSplitMenu(1, 0, false, false, false, 4);
  CHECK(Labels(single) == (std::vector<std::u16string>{u"Add Right Split", u"Add Left Split"}));
  CHECK(single[0].enabled && single[1].enabled);
  CHECK(single[0].action == PageSplitAction::kAddAfter && single[1].action == PageSplitAction::kAddBefore);
  for (const auto& item : PageSplitMenu(1, 0, false, false, true, 4)) CHECK(!item.enabled);

  auto middle = PageSplitMenu(3, 1, false, false, false, 4);
  CHECK(Labels(middle) == (std::vector<std::u16string>{
                              u"Move Left", u"Move Right", u"-", u"Add Right Split", u"Add Left Split", u"-",
                              u"Separate Tab from Split", u"Convert to Vertical Split View", u"-",
                              u"Copy Split Links"}));
  for (const auto& item : middle) CHECK(item.enabled);
  CHECK(!Find(PageSplitMenu(3, 0, false, false, false, 4), PageSplitAction::kMoveEarlier)->enabled);
  CHECK(Find(PageSplitMenu(3, 0, false, false, false, 4), PageSplitAction::kMoveLater)->enabled);
  CHECK(!Find(PageSplitMenu(3, 2, false, false, false, 4), PageSplitAction::kMoveLater)->enabled);
  // Four pages are full.
  const auto full = PageSplitMenu(4, 1, false, false, false, 4);
  CHECK(!Find(full, PageSplitAction::kAddAfter)->enabled && !Find(full, PageSplitAction::kAddBefore)->enabled);
  CHECK(Find(full, PageSplitAction::kSeparate)->enabled);
  // A pinned split offers no neighbour on either side (the command refuses one
  // beside a pinned page), and keeps its other actions.
  for (int pages : {2, 3}) {
    const auto pinned = PageSplitMenu(pages, 0, false, false, true, 4);
    CHECK(!Find(pinned, PageSplitAction::kAddAfter)->enabled);
    CHECK(!Find(pinned, PageSplitAction::kAddBefore)->enabled);
    for (auto action : {PageSplitAction::kMoveLater, PageSplitAction::kSeparate, PageSplitAction::kConvert,
                        PageSplitAction::kCopyLinks})
      CHECK(Find(pinned, action)->enabled);
  }
  CHECK(!PageCanTakeSplitNeighbour(/*pinned=*/true, 1, 4));
  CHECK(!PageCanTakeSplitNeighbour(true, 2, 4));
  CHECK(PageCanTakeSplitNeighbour(false, 1, 4) && PageCanTakeSplitNeighbour(false, 3, 4));
  CHECK(!PageCanTakeSplitNeighbour(false, 4, 4));

  // Stacked: up, down, below, above.
  const auto stacked = PageSplitMenu(2, 1, true, false, false, 4);
  CHECK(Labels(stacked) == (std::vector<std::u16string>{
                               u"Move Up", u"Move Down", u"-", u"Add Split Below", u"Add Split Above", u"-",
                               u"Separate Tab from Split", u"Convert to Horizontal Split View", u"-",
                               u"Copy Split Links"}));
  CHECK(stacked[0].enabled && !stacked[1].enabled);
  // Right to left, side by side: "left" is later; stacked is unchanged.
  const auto mirrored = PageSplitMenu(3, 0, false, true, false, 4);
  CHECK(mirrored[0].action == PageSplitAction::kMoveLater && mirrored[0].enabled);
  CHECK(mirrored[1].action == PageSplitAction::kMoveEarlier && !mirrored[1].enabled);
  CHECK(mirrored[3].action == PageSplitAction::kAddBefore && std::u16string(mirrored[3].label) == u"Add Right Split");
  CHECK(PageSplitMenu(2, 1, true, true, false, 4)[0].action == PageSplitAction::kMoveEarlier);
  std::cout << "PAGE_BAR_SPLIT_MENU_PASS\n";
}

void WindowButtons() {
  const gfx::Rect buttons(13, 19, 62, 14);  // As macOS places them.
  // The first bar beside them leaves their room; bars below or beyond don't.
  CHECK_EQ(PageBarWindowButtonsRoom(buttons, gfx::Rect(8, 8, 600, 36), false), 13 + 62 + 10 - 8);
  CHECK_EQ(PageBarWindowButtonsRoom(buttons, gfx::Rect(48, 8, 600, 36), false), 13 + 62 + 10 - 48);
  CHECK_EQ(PageBarWindowButtonsRoom(buttons, gfx::Rect(240, 8, 600, 36), false), 0);
  CHECK_EQ(PageBarWindowButtonsRoom(buttons, gfx::Rect(8, 400, 600, 36), false), 0);
  CHECK_EQ(PageBarWindowButtonsRoom(gfx::Rect(), gfx::Rect(8, 8, 600, 36), false), 0);  // Hidden or full screen.
  CHECK_EQ(PageBarWindowButtonsRoom(buttons, gfx::Rect(8, 8, 40, 36), false), 40);     // Never more than the bar.
  // On the right (a right-to-left system).
  CHECK_EQ(PageBarWindowButtonsRoom(gfx::Rect(925, 19, 62, 14), gfx::Rect(8, 8, 984, 36), true), 992 - 915);

  // The corner shows them; the sidebar toggle at the bar's start does not.
  CHECK(InWindowButtonsTrigger({0, 0}, 1000, 52, 75, false));
  CHECK(InWindowButtonsTrigger({3, 40}, 1000, 52, 75, false));
  CHECK(InWindowButtonsTrigger({60, 2}, 1000, 52, 75, false));
  CHECK(!InWindowButtonsTrigger({22, 26}, 1000, 52, 75, false));  // The toggle.
  CHECK(!InWindowButtonsTrigger({60, 20}, 1000, 52, 75, false));
  CHECK(!InWindowButtonsTrigger({3, 52}, 1000, 52, 75, false));   // Below the header.
  CHECK(!InWindowButtonsTrigger({200, 2}, 1000, 52, 75, false));
  CHECK(!InWindowButtonsTrigger({-1, 2}, 1000, 52, 75, false));
  CHECK(InWindowButtonsTrigger({999, 10}, 1000, 52, 75, true));
  CHECK(!InWindowButtonsTrigger({3, 10}, 1000, 52, 75, true));
  // Then they stay while the pointer is on or near them.
  CHECK(InWindowButtonsKeep({22, 26}, 1000, 52, 75, false));
  CHECK(InWindowButtonsKeep({95, 55}, 1000, 52, 75, false));
  CHECK(!InWindowButtonsKeep({100, 26}, 1000, 52, 75, false));
  CHECK(!InWindowButtonsKeep({22, 60}, 1000, 52, 75, false));
  CHECK(InWindowButtonsKeep({970, 26}, 1000, 52, 75, true));
  std::cout << "PAGE_BAR_WINDOW_BUTTONS_PASS\n";
}

}  // namespace

int main() {
  base::AtExitManager manager;
  CHECK(base::i18n::InitializeICU());  // International host names.
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  BlankContrast();
  Windows();
  Tiers();
  Shield();
  SuperBoost();
  Fitting();
  Addresses();
  Captures();
  Shortening();
  Placement();
  Names();
  SplitMenu();
  WindowButtons();
  std::cout << "PAGE_BAR_POLICY_PASS\n";
}
