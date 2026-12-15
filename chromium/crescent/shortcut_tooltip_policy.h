// Copyright 2026 Crescent Authors. MIT License.
// Shortcut bubbles (crescent/shortcut_tooltip.h): a key written as keycaps, in
// running text and in words for a screen reader, for each platform; what the
// settings sentences that name keys say; and where a bubble goes. Pure rules,
// checked by shortcut_tooltip_policy_smoke.
#ifndef CRESCENT_SHORTCUT_TOOLTIP_POLICY_H_
#define CRESCENT_SHORTCUT_TOOLTIP_POLICY_H_

#include <optional>
#include <string>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "crescent/split_row.h"
#include "build/build_config.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"

namespace crescent {

// How a platform writes keys: macOS symbols run together (⇧⌘C); Windows and
// Linux words joined with "+" (Ctrl+Shift+C).
enum class ShortcutPlatform { kMac, kWindows, kLinux };

constexpr ShortcutPlatform ThisShortcutPlatform() {
#if BUILDFLAG(IS_MAC)
  return ShortcutPlatform::kMac;
#elif BUILDFLAG(IS_WIN)
  return ShortcutPlatform::kWindows;
#else
  return ShortcutPlatform::kLinux;
#endif
}

// A key as its keycap draws it and as a screen reader says it.
struct ShortcutKeyName {
  std::u16string cap;
  std::u16string spoken;
};

// The key without its modifiers; nullopt for a key with no name here (a bubble
// then shows only the function's name, never a wrong key).
inline std::optional<ShortcutKeyName> ShortcutKey(ui::KeyboardCode key, ShortcutPlatform platform) {
  const bool mac = platform == ShortcutPlatform::kMac;
  if ((key >= ui::VKEY_A && key <= ui::VKEY_Z) || (key >= ui::VKEY_0 && key <= ui::VKEY_9)) {
    // The key codes of letters and digits are their ASCII values.
    const std::u16string text(1, static_cast<char16_t>(key));
    return ShortcutKeyName{text, text};
  }
  if (key >= ui::VKEY_F1 && key <= ui::VKEY_F24) {
    const std::u16string text = u"F" + base::NumberToString16(key - ui::VKEY_F1 + 1);
    return ShortcutKeyName{text, text};
  }
  struct Named {
    ui::KeyboardCode key;
    const char16_t* mac_cap;
    const char16_t* cap;
    const char16_t* mac_spoken;
    const char16_t* spoken;
  };
  static constexpr Named kNamed[] = {
      {ui::VKEY_OEM_COMMA, u",", u",", u"Comma", u"Comma"},
      {ui::VKEY_OEM_PERIOD, u".", u".", u"Period", u"Period"},
      {ui::VKEY_OEM_2, u"/", u"/", u"Slash", u"Slash"},
      {ui::VKEY_OEM_5, u"\\", u"\\", u"Backslash", u"Backslash"},
      {ui::VKEY_OEM_1, u";", u";", u"Semicolon", u"Semicolon"},
      {ui::VKEY_OEM_7, u"'", u"'", u"Quote", u"Quote"},
      {ui::VKEY_OEM_3, u"`", u"`", u"Backtick", u"Backtick"},
      {ui::VKEY_OEM_4, u"[", u"[", u"Left Bracket", u"Left Bracket"},
      {ui::VKEY_OEM_6, u"]", u"]", u"Right Bracket", u"Right Bracket"},
      {ui::VKEY_OEM_MINUS, u"-", u"-", u"Minus", u"Minus"},
      {ui::VKEY_OEM_PLUS, u"=", u"=", u"Equals", u"Equals"},
      {ui::VKEY_SPACE, u"Space", u"Space", u"Space", u"Space"},
      {ui::VKEY_TAB, u"⇥", u"Tab", u"Tab", u"Tab"},
      {ui::VKEY_RETURN, u"↩", u"Enter", u"Return", u"Enter"},
      {ui::VKEY_ESCAPE, u"⎋", u"Esc", u"Escape", u"Escape"},
      // The Mac keyboard names its backspace key "delete".
      {ui::VKEY_BACK, u"⌫", u"Backspace", u"Delete", u"Backspace"},
      {ui::VKEY_DELETE, u"⌦", u"Delete", u"Forward Delete", u"Delete"},
      {ui::VKEY_INSERT, u"Insert", u"Insert", u"Insert", u"Insert"},
      {ui::VKEY_HOME, u"↖", u"Home", u"Home", u"Home"},
      {ui::VKEY_END, u"↘", u"End", u"End", u"End"},
      {ui::VKEY_PRIOR, u"⇞", u"Page Up", u"Page Up", u"Page Up"},
      {ui::VKEY_NEXT, u"⇟", u"Page Down", u"Page Down", u"Page Down"},
      {ui::VKEY_LEFT, u"←", u"←", u"Left Arrow", u"Left Arrow"},
      {ui::VKEY_RIGHT, u"→", u"→", u"Right Arrow", u"Right Arrow"},
      {ui::VKEY_UP, u"↑", u"↑", u"Up Arrow", u"Up Arrow"},
      {ui::VKEY_DOWN, u"↓", u"↓", u"Down Arrow", u"Down Arrow"},
  };
  for (const Named& named : kNamed) {
    if (named.key == key)
      return ShortcutKeyName{mac ? named.mac_cap : named.cap, mac ? named.mac_spoken : named.spoken};
  }
  return std::nullopt;
}

namespace internal {
// The platform's menus write the "=" key held with the main modifier as "+"
// (Zoom In is ⌘+), whether or not Shift is held for the sign.
inline bool IsPlusKey(const ui::Accelerator& shortcut, ShortcutPlatform platform) {
  const int main = platform == ShortcutPlatform::kMac ? ui::EF_COMMAND_DOWN : ui::EF_CONTROL_DOWN;
  return shortcut.key_code() == ui::VKEY_OEM_PLUS && (shortcut.modifiers() & ~ui::EF_SHIFT_DOWN) == main;
}

// The modifiers a shortcut holds, in the order the platform writes them.
inline std::vector<ShortcutKeyName> ShortcutModifiers(int flags, ShortcutPlatform platform) {
  std::vector<ShortcutKeyName> keys;
  auto add = [&](int flag, const char16_t* cap, const char16_t* spoken) {
    if (flags & flag) keys.push_back({cap, spoken});
  };
  if (platform == ShortcutPlatform::kMac) {
    add(ui::EF_FUNCTION_DOWN, u"fn", u"Function");
    add(ui::EF_CONTROL_DOWN, u"⌃", u"Control");
    add(ui::EF_ALT_DOWN, u"⌥", u"Option");
    add(ui::EF_SHIFT_DOWN, u"⇧", u"Shift");
    add(ui::EF_COMMAND_DOWN, u"⌘", u"Command");
  } else {
    const bool windows = platform == ShortcutPlatform::kWindows;
    add(ui::EF_COMMAND_DOWN, windows ? u"Win" : u"Super", windows ? u"Windows" : u"Super");
    add(ui::EF_FUNCTION_DOWN, u"Fn", u"Function");
    add(ui::EF_CONTROL_DOWN, u"Ctrl", u"Control");
    add(ui::EF_ALT_DOWN, u"Alt", u"Alt");
    add(ui::EF_SHIFT_DOWN, u"Shift", u"Shift");
  }
  return keys;
}
// A shortcut as written: its modifiers, then its key. Empty for a key with no
// name, so half a shortcut is never shown.
inline std::vector<ShortcutKeyName> ShortcutParts(const ui::Accelerator& shortcut, ShortcutPlatform platform) {
  const bool plus = IsPlusKey(shortcut, platform);
  const auto key = plus ? ShortcutKeyName{u"+", u"Plus"} : ShortcutKey(shortcut.key_code(), platform);
  if (!key) return {};
  auto parts = ShortcutModifiers(plus ? shortcut.modifiers() & ~ui::EF_SHIFT_DOWN : shortcut.modifiers(), platform);
  parts.push_back(*key);
  return parts;
}
}  // namespace internal

// One entry per keycap, in writing order; empty for a key with no name.
inline std::vector<std::u16string> ShortcutKeycaps(const ui::Accelerator& shortcut, ShortcutPlatform platform) {
  std::vector<std::u16string> caps;
  for (auto& part : internal::ShortcutParts(shortcut, platform)) caps.push_back(std::move(part.cap));
  return caps;
}

// For running text: "⇧⌘C", "Ctrl+Shift+C". Empty without a nameable key.
inline std::u16string ShortcutInlineText(const std::optional<ui::Accelerator>& shortcut,
                                         ShortcutPlatform platform) {
  if (!shortcut) return {};
  std::u16string text;
  for (const std::u16string& cap : ShortcutKeycaps(*shortcut, platform)) {
    if (!text.empty() && platform != ShortcutPlatform::kMac) text += u"+";
    text += cap;
  }
  return text;
}

// In words: "Shift Command C", "Control Shift C". Empty without a nameable key.
inline std::u16string ShortcutSpokenText(const std::optional<ui::Accelerator>& shortcut,
                                         ShortcutPlatform platform) {
  if (!shortcut) return {};
  std::u16string text;
  for (const ShortcutKeyName& part : internal::ShortcutParts(*shortcut, platform)) {
    if (!text.empty()) text += u" ";
    text += part.spoken;
  }
  return text;
}

// What a screen reader says after a button's name: the button's own help, then
// the key. Empty when there is neither.
inline std::u16string ShortcutDescription(const std::u16string& help,
                                          const std::optional<ui::Accelerator>& shortcut,
                                          ShortcutPlatform platform) {
  std::u16string text = help;
  const std::u16string spoken = ShortcutSpokenText(shortcut, platform);
  if (spoken.empty()) return text;
  if (!text.empty()) text += u". ";
  return text + u"Keyboard shortcut: " + spoken;
}

// The name on a tab row's close button: a Today tab goes to the archive; a pin
// or a private tab is only closed.
inline std::u16string TabCloseTipName(bool pinned, bool off_the_record) {
  return pinned || off_the_record ? u"Close Tab" : u"Archive Tab";
}
// A tab row's close button, as it is drawn: its bubble's name, and whether it
// shows the Close Tab key. nullopt: no bubble.
struct TabCloseTip {
  std::u16string name;
  bool key = false;
};
// A page on its own has a bubble while it is in front; a pin on its own has one on its button (crescent/split_row.h
// PinRowButton). Each page of the split
// view in front has one, naming that page (crescent/split_row.h), with the key
// on the page the key would close.
inline std::optional<TabCloseTip> TabCloseTipFor(bool pinned, bool off_the_record, bool split, bool activated,
                                                 bool foreground, PinRowButton pin_button = PinRowButton::kNone) {
  // A pin on its own names what its button does, whichever row it is; the key only on the one in front.
  if (pin_button != PinRowButton::kNone)
    return TabCloseTip{PinRowButtonName(pin_button), PinRowButtonNamesCloseKey(pin_button, activated)};
  if (split && !pinned) {
    if (!foreground) return std::nullopt;
    return TabCloseTip{SplitPageCloseName(off_the_record), activated};
  }
  if (!activated) return std::nullopt;
  return TabCloseTip{TabCloseTipName(pinned, off_the_record), true};
}

// Pointer rest before a bubble shows, as the other sidebar hover cards.
inline constexpr base::TimeDelta kShortcutTipDelay = base::Milliseconds(350);
// A button this near the window's bottom (the sidebar footer) has its bubble
// above it; one this near a side has its bubble grow away from that side.
inline constexpr int kShortcutTipRoomBelow = 64;
inline constexpr int kShortcutTipSide = 96;

enum class ShortcutTipSideAlign { kCenter, kLeft, kRight };
struct ShortcutTipPlace {
  bool above = false;
  ShortcutTipSideAlign align = ShortcutTipSideAlign::kCenter;
  friend bool operator==(const ShortcutTipPlace&, const ShortcutTipPlace&) = default;
};

// Where the bubble of a button goes, in screen coordinates (visual left and
// right, whatever the text direction).
inline ShortcutTipPlace PlaceShortcutTip(int button_left, int button_right, int button_bottom,
                                         int window_left, int window_right, int window_bottom) {
  ShortcutTipPlace place;
  place.above = window_bottom - button_bottom < kShortcutTipRoomBelow;
  const int center = (button_left + button_right) / 2;
  if (center - window_left < kShortcutTipSide)
    place.align = ShortcutTipSideAlign::kLeft;
  else if (window_right - center < kShortcutTipSide)
    place.align = ShortcutTipSideAlign::kRight;
  return place;
}

// --- Settings sentences that name keys: no key is named once it is unbound ---

inline std::u16string EdgeRevealHint(const std::u16string& sidebar_keys) {
  const std::u16string keys = sidebar_keys.empty() ? std::u16string() : u" (" + sidebar_keys + u")";
  return u"With the sidebar hidden" + keys +
         u", rest the pointer at the window’s edge on the sidebar’s side to show it over the page. It slides away "
         u"when the pointer leaves.";
}

inline std::u16string PeekSettingsHint(const std::u16string& open_keys, const std::u16string& close_keys) {
  const std::u16string close = close_keys.empty() ? u"Esc" : close_keys + u" or Esc";
  if (!open_keys.empty()) return u"Press " + open_keys + u" to open a Peek as a tab, or " + close + u" to close it.";
  return u"Choose Open as Tab to keep a Peek, or press " + close + u" to close it.";
}

inline std::u16string QuickWindowSettingsHint(const std::u16string& open_keys, const std::u16string& close_keys) {
  if (open_keys.empty()) {
    const std::u16string open = u"Use the button to open the page in the Space it shows";
    return close_keys.empty() ? open + u"." : open + u", or press " + close_keys + u" to close it.";
  }
  const std::u16string open = u"Press " + open_keys + u" to open the page in the Space shown on the button";
  return close_keys.empty() ? open + u"." : open + u", or " + close_keys + u" to close it.";
}

// The recent-tab switcher's key is fixed (Control+Tab), written for the platform.
inline std::u16string TabSwitcherSettingsLabel(ShortcutPlatform platform) {
  return platform == ShortcutPlatform::kMac ? u"Switch between recent tabs with ⌃Tab"
                                            : u"Switch between recent tabs with Ctrl+Tab";
}
inline std::u16string TabSwitcherSettingsHint(ShortcutPlatform platform) {
  return platform == ShortcutPlatform::kMac
             ? u"Press ⌃Tab to go back to your last tab. Hold ⌃ and press Tab to see your recent tabs, then let go "
               u"to switch."
             : u"Press Ctrl+Tab to go back to your last tab. Hold Ctrl and press Tab to see your recent tabs, then "
               u"let go to switch.";
}

}  // namespace crescent

#endif  // CRESCENT_SHORTCUT_TOOLTIP_POLICY_H_
