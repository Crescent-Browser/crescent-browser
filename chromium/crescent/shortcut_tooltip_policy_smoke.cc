// Copyright 2026 Crescent Authors. MIT License.
// Shortcut bubbles' pure rules: keycaps, running text and spoken words for
// macOS, Windows and Linux (no Windows or Linux build is needed to check
// theirs), the description a screen reader hears, where a bubble goes, and the
// settings sentences that name keys.
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/shortcut_tooltip_policy.h"

namespace {

using namespace crescent;  // A test of this header's names.

int g_checks = 0;
#define EXPECT(condition)  \
  do {                     \
    ++g_checks;            \
    CHECK(condition);      \
  } while (false)

constexpr auto kMac = ShortcutPlatform::kMac;
constexpr auto kWindows = ShortcutPlatform::kWindows;
constexpr auto kLinux = ShortcutPlatform::kLinux;

ui::Accelerator Key(ui::KeyboardCode key, int flags) { return ui::Accelerator(key, flags); }

std::u16string Caps(const ui::Accelerator& key, ShortcutPlatform platform) {
  std::u16string joined;
  for (const std::u16string& cap : ShortcutKeycaps(key, platform)) joined += u"[" + cap + u"]";
  return joined;
}

constexpr int kCommand = ui::EF_COMMAND_DOWN;
constexpr int kControl = ui::EF_CONTROL_DOWN;
constexpr int kShift = ui::EF_SHIFT_DOWN;
constexpr int kAlt = ui::EF_ALT_DOWN;

void MacKeys() {
  // The reference bubble: Copy Link, three keycaps in the Mac's order.
  const ui::Accelerator copy = Key(ui::VKEY_C, kCommand | kShift);
  EXPECT(Caps(copy, kMac) == u"[⇧][⌘][C]");
  EXPECT(ShortcutInlineText(copy, kMac) == u"⇧⌘C");
  EXPECT(ShortcutSpokenText(copy, kMac) == u"Shift Command C");
  // All modifiers, whatever order the flags are given in: ⌃⌥⇧⌘.
  const ui::Accelerator all = Key(ui::VKEY_K, kCommand | kShift | kAlt | kControl);
  EXPECT(Caps(all, kMac) == u"[⌃][⌥][⇧][⌘][K]");
  EXPECT(ShortcutSpokenText(all, kMac) == u"Control Option Shift Command K");
  EXPECT(Caps(Key(ui::VKEY_F, ui::EF_FUNCTION_DOWN | kControl), kMac) == u"[fn][⌃][F]");
  EXPECT(Caps(Key(ui::VKEY_OEM_4, kCommand), kMac) == u"[⌘][[]");
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_OEM_4, kCommand), kMac) == u"Command Left Bracket");
  EXPECT(Caps(Key(ui::VKEY_OEM_MINUS, kControl | kShift), kMac) == u"[⌃][⇧][-]");
  EXPECT(Caps(Key(ui::VKEY_OEM_PERIOD, kCommand), kMac) == u"[⌘][.]");
  EXPECT(Caps(Key(ui::VKEY_1, kControl), kMac) == u"[⌃][1]");
  EXPECT(Caps(Key(ui::VKEY_BACK, kCommand | kShift), kMac) == u"[⇧][⌘][⌫]");
  // The key a Mac calls delete.
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_BACK, kCommand), kMac) == u"Command Delete");
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_DELETE, kCommand), kMac) == u"Command Forward Delete");
  EXPECT(Caps(Key(ui::VKEY_TAB, kControl), kMac) == u"[⌃][⇥]");
  EXPECT(Caps(Key(ui::VKEY_RETURN, kCommand), kMac) == u"[⌘][↩]");
  EXPECT(Caps(Key(ui::VKEY_ESCAPE, kCommand), kMac) == u"[⌘][⎋]");
  EXPECT(Caps(Key(ui::VKEY_SPACE, kControl | kAlt), kMac) == u"[⌃][⌥][Space]");
  EXPECT(ShortcutInlineText(Key(ui::VKEY_SPACE, kControl | kAlt), kMac) == u"⌃⌥Space");
  EXPECT(Caps(Key(ui::VKEY_LEFT, kCommand | kAlt), kMac) == u"[⌥][⌘][←]");
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_RIGHT, kCommand), kMac) == u"Command Right Arrow");
  EXPECT(Caps(Key(ui::VKEY_F12, 0), kMac) == u"[F12]");
  EXPECT(Caps(Key(ui::VKEY_F1, 0), kMac) == u"[F1]");
  EXPECT(Caps(Key(ui::VKEY_F24, 0), kMac) == u"[F24]");
  EXPECT(Caps(Key(ui::VKEY_0, kCommand), kMac) == u"[⌘][0]");
  EXPECT(Caps(Key(ui::VKEY_A, kCommand), kMac) == u"[⌘][A]");
  EXPECT(Caps(Key(ui::VKEY_Z, kCommand), kMac) == u"[⌘][Z]");
  // Zoom In as the menu writes it, with or without Shift for the sign (the
  // Mac's own key is Shift+Command+"="); with other modifiers the key keeps its
  // own sign (Split Right's Control+Shift+"=").
  EXPECT(Caps(Key(ui::VKEY_OEM_PLUS, kCommand), kMac) == u"[⌘][+]");
  EXPECT(Caps(Key(ui::VKEY_OEM_PLUS, kCommand | kShift), kMac) == u"[⌘][+]");
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_OEM_PLUS, kCommand | kShift), kMac) == u"Command Plus");
  EXPECT(Caps(Key(ui::VKEY_OEM_PLUS, kControl | kShift), kMac) == u"[⌃][⇧][=]");
  EXPECT(Caps(Key(ui::VKEY_OEM_PLUS, kCommand | kAlt), kMac) == u"[⌥][⌘][=]");
  EXPECT(ShortcutInlineText(Key(ui::VKEY_OEM_PLUS, kControl), kWindows) == u"Ctrl++");
  EXPECT(ShortcutInlineText(Key(ui::VKEY_OEM_PLUS, kControl | kShift), kLinux) == u"Ctrl++");
  EXPECT(ShortcutInlineText(Key(ui::VKEY_OEM_PLUS, kControl | kAlt), kLinux) == u"Ctrl+Alt+=");
  // A key with no name shows no keycaps at all, never half of a shortcut.
  EXPECT(ShortcutKeycaps(Key(ui::VKEY_MEDIA_PLAY_PAUSE, kCommand), kMac).empty());
  EXPECT(ShortcutInlineText(Key(ui::VKEY_MEDIA_PLAY_PAUSE, kCommand), kMac).empty());
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_UNKNOWN, kCommand), kMac).empty());
  EXPECT(ShortcutInlineText(std::nullopt, kMac).empty() && ShortcutSpokenText(std::nullopt, kMac).empty());
  std::cout << "SHORTCUT_MAC_KEYS_PASS\n";
}

void WindowsAndLinuxKeys() {
  const ui::Accelerator copy = Key(ui::VKEY_C, kControl | kShift);
  for (auto platform : {kWindows, kLinux}) {
    EXPECT(Caps(copy, platform) == u"[Ctrl][Shift][C]");
    EXPECT(ShortcutInlineText(copy, platform) == u"Ctrl+Shift+C");
    EXPECT(ShortcutSpokenText(copy, platform) == u"Control Shift C");
    EXPECT(Caps(Key(ui::VKEY_K, kShift | kAlt | kControl), platform) == u"[Ctrl][Alt][Shift][K]");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_BACK, kControl), platform) == u"Ctrl+Backspace");
    EXPECT(ShortcutSpokenText(Key(ui::VKEY_BACK, kControl), platform) == u"Control Backspace");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_DELETE, kControl | kShift), platform) == u"Ctrl+Shift+Delete");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_RETURN, kAlt), platform) == u"Alt+Enter");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_ESCAPE, kShift), platform) == u"Shift+Esc");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_TAB, kControl), platform) == u"Ctrl+Tab");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_LEFT, kAlt), platform) == u"Alt+←");
    EXPECT(ShortcutSpokenText(Key(ui::VKEY_LEFT, kAlt), platform) == u"Alt Left Arrow");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_NEXT, kControl), platform) == u"Ctrl+Page Down");
    EXPECT(ShortcutInlineText(Key(ui::VKEY_F5, 0), platform) == u"F5");
    // No Mac symbols anywhere.
    for (const ui::Accelerator& key : {copy, Key(ui::VKEY_RETURN, kControl | kAlt | kShift)}) {
      for (const std::u16string& cap : ShortcutKeycaps(key, platform))
        EXPECT(cap.find_first_of(u"⌘⌃⌥⇧↩⌫⎋⇥") == std::u16string::npos);
    }
  }
  EXPECT(Caps(Key(ui::VKEY_S, kCommand | kShift), kWindows) == u"[Win][Shift][S]");
  EXPECT(Caps(Key(ui::VKEY_S, kCommand), kLinux) == u"[Super][S]");
  EXPECT(ShortcutSpokenText(Key(ui::VKEY_S, kCommand), kWindows) == u"Windows S");
  std::cout << "SHORTCUT_WINDOWS_LINUX_KEYS_PASS\n";
}

void Descriptions() {
  EXPECT(ShortcutDescription(u"", Key(ui::VKEY_OEM_4, kCommand), kMac) ==
         u"Keyboard shortcut: Command Left Bracket");
  // Unbound, a screen reader hears only the name (and the button's own help).
  EXPECT(ShortcutDescription(u"", std::nullopt, kMac).empty());
  EXPECT(ShortcutDescription(u"Right-click for Space options", std::nullopt, kMac) ==
         u"Right-click for Space options");
  EXPECT(ShortcutDescription(u"Right-click for Space options", Key(ui::VKEY_2, kControl), kWindows) ==
         u"Right-click for Space options. Keyboard shortcut: Control 2");
  EXPECT(TabCloseTipName(false, false) == u"Archive Tab");
  EXPECT(TabCloseTipName(true, false) == u"Close Tab");
  EXPECT(TabCloseTipName(false, true) == u"Close Tab");
  // A page on its own has its bubble while in front, with the key.
  EXPECT(TabCloseTipFor(false, false, false, true, true)->name == u"Archive Tab");
  EXPECT(TabCloseTipFor(true, false, false, true, true)->name == u"Close Tab");
  EXPECT(TabCloseTipFor(false, false, false, true, true)->key);
  EXPECT(!TabCloseTipFor(false, false, false, false, false));
  // Every page of the split view in front says it archives that page; the key
  // is the page's it would act on.
  EXPECT(TabCloseTipFor(false, false, true, false, true)->name == u"Archive This Tab");
  EXPECT(!TabCloseTipFor(false, false, true, false, true)->key);
  EXPECT(TabCloseTipFor(false, false, true, true, true)->key);
  EXPECT(TabCloseTipFor(false, true, true, true, true)->name == u"Close This Tab");
  EXPECT(!TabCloseTipFor(false, false, true, false, false));
  // A pin on its own names its button: "−" says it keeps the pin, with the key only on the page in front; "×" removes it.
  EXPECT(TabCloseTipFor(true, false, false, false, false, PinRowButton::kUnload)->name == u"Close and Keep Pinned");
  EXPECT(!TabCloseTipFor(true, false, false, false, false, PinRowButton::kUnload)->key);
  EXPECT(TabCloseTipFor(true, false, false, true, true, PinRowButton::kUnload)->key);
  EXPECT(TabCloseTipFor(true, false, false, false, false, PinRowButton::kRemove)->name == u"Remove Pin");
  EXPECT(!TabCloseTipFor(true, false, false, true, true, PinRowButton::kRemove)->key);
  EXPECT(TabCloseTipFor(true, false, false, true, true, PinRowButton::kNone)->name == u"Close Tab");
  std::cout << "SHORTCUT_DESCRIPTIONS_PASS\n";
}

void Placement() {
  // A window 1200 wide and 900 tall at (22, 52).
  auto at = [](int left, int right, int bottom) { return PlaceShortcutTip(left, right, bottom, 22, 1222, 952); };
  // A page bar button at the top: below, centred.
  EXPECT((at(600, 628, 92) == ShortcutTipPlace{false, ShortcutTipSideAlign::kCenter}));
  // The sidebar footer: above, growing rightwards from the window's left side.
  EXPECT((at(30, 62, 934) == ShortcutTipPlace{true, ShortcutTipSideAlign::kLeft}));
  EXPECT((at(1182, 1210, 92) == ShortcutTipPlace{false, ShortcutTipSideAlign::kRight}));
  EXPECT(at(600, 628, 952 - kShortcutTipRoomBelow).above == false);
  EXPECT(at(600, 628, 952 - kShortcutTipRoomBelow + 1).above);
  EXPECT(at(22 + kShortcutTipSide - 15, 22 + kShortcutTipSide + 13, 92).align == ShortcutTipSideAlign::kLeft);
  EXPECT(at(22 + kShortcutTipSide - 14, 22 + kShortcutTipSide + 14, 92).align == ShortcutTipSideAlign::kCenter);
  EXPECT(at(1222 - kShortcutTipSide - 13, 1222 - kShortcutTipSide + 15, 92).align == ShortcutTipSideAlign::kRight);
  EXPECT(at(1222 - kShortcutTipSide - 14, 1222 - kShortcutTipSide + 14, 92).align ==
         ShortcutTipSideAlign::kCenter);
  std::cout << "SHORTCUT_PLACEMENT_PASS\n";
}

void SettingsSentences() {
  // The sidebar's key follows the person's binding, and is not named once gone.
  EXPECT(EdgeRevealHint(u"⌘S").starts_with(u"With the sidebar hidden (⌘S), rest"));
  EXPECT(EdgeRevealHint(u"⌃⇧U").starts_with(u"With the sidebar hidden (⌃⇧U), rest"));
  EXPECT(EdgeRevealHint(u"").starts_with(u"With the sidebar hidden, rest"));
  EXPECT(EdgeRevealHint(u"").find(u'(') == std::u16string::npos);
  EXPECT(PeekSettingsHint(u"⌘O", u"⌘W") == u"Press ⌘O to open a Peek as a tab, or ⌘W or Esc to close it.");
  EXPECT(PeekSettingsHint(u"⌘O", u"") == u"Press ⌘O to open a Peek as a tab, or Esc to close it.");
  EXPECT(PeekSettingsHint(u"", u"⌘W") == u"Choose Open as Tab to keep a Peek, or press ⌘W or Esc to close it.");
  EXPECT(PeekSettingsHint(u"", u"") == u"Choose Open as Tab to keep a Peek, or press Esc to close it.");
  EXPECT(QuickWindowSettingsHint(u"⌘O", u"⌘W") ==
         u"Press ⌘O to open the page in the Space shown on the button, or ⌘W to close it.");
  EXPECT(QuickWindowSettingsHint(u"Ctrl+O", u"") ==
         u"Press Ctrl+O to open the page in the Space shown on the button.");
  EXPECT(QuickWindowSettingsHint(u"", u"⌘W") ==
         u"Use the button to open the page in the Space it shows, or press ⌘W to close it.");
  EXPECT(QuickWindowSettingsHint(u"", u"") == u"Use the button to open the page in the Space it shows.");
  EXPECT(TabSwitcherSettingsLabel(kMac) == u"Switch between recent tabs with ⌃Tab");
  EXPECT(TabSwitcherSettingsLabel(kWindows) == u"Switch between recent tabs with Ctrl+Tab");
  EXPECT(TabSwitcherSettingsHint(kMac).find(u"Hold ⌃ and press Tab") != std::u16string::npos);
  EXPECT(TabSwitcherSettingsHint(kLinux).find(u'⌃') == std::u16string::npos);
  // App text says computer, never Mac.
  for (const std::u16string& text : {EdgeRevealHint(u""), PeekSettingsHint(u"", u""), QuickWindowSettingsHint(u"", u""),
                                     TabSwitcherSettingsHint(kMac), TabSwitcherSettingsHint(kWindows)})
    EXPECT(text.find(u"Mac") == std::u16string::npos);
  std::cout << "SHORTCUT_SETTINGS_SENTENCES_PASS\n";
}

}  // namespace

int main() {
  MacKeys();
  WindowsAndLinuxKeys();
  Descriptions();
  Placement();
  SettingsSentences();
  std::cout << "SHORTCUT_TOOLTIP_POLICY_PASS " << g_checks << " checks\n";
}
