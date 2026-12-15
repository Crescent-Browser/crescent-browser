// Copyright 2026 Crescent Authors. MIT License.
// Shortcut bubbles on icon buttons, as in Arc: resting the pointer on a button
// shows its function's name and keycaps for the current binding, in a dark
// rounded bubble that replaces the system tooltip; a screen reader hears the
// same key after the button's name. The pure rules are in
// shortcut_tooltip_policy.h. Declarations only; defined in
// crescent/shortcut_tooltip.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "ui/base/accelerators/accelerator.h"

class BrowserWindowInterface;
namespace tabs {
class TabInterface;
}
namespace views {
class View;
}

namespace crescent {

// What a button's bubble says now.
struct ShortcutTip {
  // The function, as the button names it. Empty shows no bubble: a button with
  // a hover card of its own, whose key the screen reader still hears.
  std::u16string name;
  std::optional<ui::Accelerator> shortcut;      // Its present key; none shows the name alone.
  std::u16string detail;                        // A few words beside the name (a Space's Profile).
  std::u16string help;                          // For the screen reader's description only.
  // Run as the bubble shows, to put away what would cover it.
  base::RepeatingClosure before_show;
};
// Asked whenever the bubble shows and whenever the key may have changed;
// nullopt shows no bubble.
using ShortcutTipSource = base::RepeatingCallback<std::optional<ShortcutTip>()>;

// The key that runs `command` in `browser` now: the person's own binding, which
// may be none, else the platform's (crescent/settings_shortcuts.h,
// EffectiveShortcut). Only normal windows take the person's bindings.
std::optional<ui::Accelerator> CurrentShortcut(BrowserWindowInterface* browser, int command);
// CurrentShortcut in running text ("⇧⌘C", "Ctrl+Shift+C"); empty without one.
std::u16string CurrentShortcutText(BrowserWindowInterface* browser, int command);

// Gives `view` the bubble instead of the system tooltip, replacing an earlier
// one. The view keeps its accessible name; its accessible description carries
// the key. `source` is owned by the view.
void SetShortcutTooltip(views::View* view, ShortcutTipSource source);
// As above for a button whose name and command stay the same.
void SetShortcutTooltip(views::View* view, BrowserWindowInterface* browser, std::u16string name, int command);
// As above for a button that names itself with its tooltip text, which may
// change (Collapse Tabs, Expand Tabs).
void SetShortcutTooltip(views::View* view, BrowserWindowInterface* browser, int command);
// As above for a button whose window is known only once it is in it (the find
// bar's): the key is the one of that browser window.
void SetWindowShortcutTooltip(views::View* view, int command);
// A button named by its tooltip text with a fixed key of its own (the find
// bar's Close: Esc).
void SetKeyShortcutTooltip(views::View* view, const ui::Accelerator& shortcut);
// The tip may have changed (Reload became Stop, the pane in use, a binding):
// the screen reader's description follows, and a bubble showing for `view`
// is drawn again if it now says something else. A changed binding does this by
// itself.
void RefreshShortcutTooltip(views::View* view);

// A tab row's close button (crescent/shortcut_tooltip_policy.h TabCloseTipFor):
// its bubble names the Close Tab key only while the row's tab is the active one,
// which is the tab the key closes. `before_show`
// puts away the tab's hover card, which would cover the bubble.
void SetTabCloseShortcutTooltip(views::View* close_button,
                                base::RepeatingCallback<const tabs::TabInterface*()> tab,
                                base::RepeatingClosure before_show);

// The keycaps of `shortcut` for another popup of the window (the recent
// downloads), in that popup's colours; null without a nameable key.
std::unique_ptr<views::View> CreateShortcutKeycaps(const std::optional<ui::Accelerator>& shortcut);

}  // namespace crescent
