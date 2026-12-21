// Copyright 2026 Crescent Authors. MIT License.
// "Use Both" shortcuts: the page gets the key first; if it keeps it, a hint
// appears and a second press within two seconds runs the browser command.
// This is the routing state for one window, without any browser types.
#ifndef CRESCENT_USE_BOTH_POLICY_H_
#define CRESCENT_USE_BOTH_POLICY_H_

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

#include "base/time/time.h"

namespace crescent {

// Who gets a shortcut when a website also uses it.
enum class ShortcutPriority {
  kBrowser,  // The browser runs the command; the page never sees the key.
  kBoth,     // The page first; press again within 2 s for the browser.
  kWebsite,  // The page first; the browser runs it only if the page lets go.
};

inline std::string_view ShortcutPriorityName(ShortcutPriority priority) {
  switch (priority) {
    case ShortcutPriority::kBrowser: return "browser";
    case ShortcutPriority::kBoth: return "both";
    case ShortcutPriority::kWebsite: return "website";
  }
  return "browser";
}

inline std::optional<ShortcutPriority> ParseShortcutPriority(std::string_view name) {
  for (auto priority : {ShortcutPriority::kBrowser, ShortcutPriority::kBoth,
                        ShortcutPriority::kWebsite}) {
    if (ShortcutPriorityName(priority) == name) return priority;
  }
  return std::nullopt;
}

// Whether a command's key is the browser's before the page sees it: `chosen` (Settings, or the line for the key) wins, everywhere; else Use Both leaves it to the
// page first (then a second press); else a command that is browser first by default (`browser_first_default`) reserves it, but not while docked DevTools has the
// focus (`devtools_focused`: its keys are its own, and the command then has the rule it had before, the page's) and only while it can run (`can_run`: Cmd+S with
// tabs on top has no sidebar to toggle, so the page keeps the key, as with the Arc-parity keys). None: nothing here says, so Chromium's own reserved-key rule decides.
// The key is the one bound to the command now, so a rebound command carries the reservation and the old key is free.
inline std::optional<bool> ReservedByChoiceOrDefault(std::optional<ShortcutPriority> chosen, bool defaults_to_use_both, bool browser_first_default,
                                                     bool devtools_focused, bool can_run) {
  if (chosen) return *chosen == ShortcutPriority::kBrowser;
  if (defaults_to_use_both) return false;
  if (browser_first_default) return !devtools_focused && can_run;
  return std::nullopt;
}

// Who gets a key that a line of keybindings.toml has a priority for. `usual` is the browser's rule for the command, `line` the line's priority. The rule
// stays where the browser claims the command for now (a Peek's ⌘W, a Quick Window's ⌘O), in windows that are not ordinary ones, in fullscreen and
// without a line.
inline ShortcutPriority PriorityWithLine(ShortcutPriority usual, std::optional<ShortcutPriority> line,
                                         bool ordinary_window, bool fullscreen, bool claimed) {
  if (claimed || !ordinary_window || fullscreen) return usual;
  return line.value_or(usual);
}

// What the key was pressed on. A press only pairs with an earlier one on the
// same page (WebContents and committed entry) and with the same focus.
struct UseBothContext {
  uintptr_t page = 0;
  int entry = 0;
  uintptr_t focus = 0;
  friend bool operator==(const UseBothContext&, const UseBothContext&) = default;
};

struct UseBothPress {
  int command = 0;
  // Identifies the key event across its trip to the page and back.
  base::TimeTicks event_time;
  base::TimeTicks now;
  bool repeat = false;
  UseBothContext context;
};

class UseBothTracker {
 public:
  static constexpr base::TimeDelta kWindow = base::Seconds(2);
  static constexpr base::TimeDelta kHintDelay = base::Milliseconds(250);

  enum class Route {
    kForward,  // Send the key to the page.
    kRunNow,   // A second press: run the command; the page never sees it.
  };

  // Called before the page sees a key bound to a Use Both command.
  Route BeforePage(const UseBothPress& press) {
    // Auto-repeat neither arms nor fires.
    if (press.repeat) return Route::kForward;
    if (pending_ && pending_->command == press.command &&
        pending_->context == press.context &&
        press.event_time != pending_->event_time &&
        press.now - pending_->now <= kWindow) {
      // If the page lets the first press go after all, it must not run twice.
      ran_first_ = pending_->event_time;
      pending_.reset();
      return Route::kRunNow;
    }
    pending_ = press;
    return Route::kForward;
  }

  // The page did not handle the key event stamped `event_time`. Returns true
  // when the browser must drop it, because a second press already ran its
  // command. Otherwise the command runs as it always has, and no hint shows.
  bool ReturnedUnhandled(base::TimeTicks event_time) {
    if (ran_first_ == event_time) {
      ran_first_.reset();
      return true;
    }
    if (pending_ && pending_->event_time == event_time) pending_.reset();
    return false;
  }

  // The command to hint at, if the page is still holding the first press.
  std::optional<int> HintDue(base::TimeTicks now, const UseBothContext& context) const {
    if (!pending_ || pending_->context != context) return std::nullopt;
    const base::TimeDelta age = now - pending_->now;
    if (age < kHintDelay || age >= kWindow) return std::nullopt;
    return pending_->command;
  }

  // How long the hint may stay: the rest of the two-second window.
  base::TimeDelta HintRemaining(base::TimeTicks now) const {
    return pending_ ? std::max(kWindow - (now - pending_->now), base::TimeDelta())
                    : base::TimeDelta();
  }

  // Page, focus or navigation changed: forget the first press.
  void Reset() { pending_.reset(); }

  bool armed() const { return pending_.has_value(); }

 private:
  std::optional<UseBothPress> pending_;
  std::optional<base::TimeTicks> ran_first_;
};

}  // namespace crescent

#endif  // CRESCENT_USE_BOTH_POLICY_H_
