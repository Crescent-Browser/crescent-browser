// Copyright 2026 Crescent Authors. MIT License.
// Quick Window, as Arc's Little Arc (port plan backlog item 5): a web link
// opened from another app shows in a small window of its own instead of a
// tab. "Open in <Space>" (⌘O) moves the page into the main window, in its
// current Space. The attached menu moves it into a chosen Space in the same
// Profile. ⌘W closes it. Quick
// Windows are not restored with the session. The rules are in
// quick_window_policy.h. Compiled with the browser view; the hooks are in
// patches 0007 (app_controller_mac.mm for links from other apps) and 0006
// (ToolbarView for the button), and Peek's command hooks for ⌘O.
#pragma once

#include <memory>
#include <optional>

#include "build/build_config.h"
#include "ui/events/event.h"

class BrowserWindowInterface;
class GURL;
class LocationBarModel;
class OmniboxViewViews;
class Profile;
namespace url { class Origin; }
namespace content { struct OpenURLParams; }
namespace gfx { class Canvas; }
namespace views { class View; }

namespace crescent {

// A link from another app: a link routing rule's Space gets it as a tab
// (link_routing.h); otherwise it opens in a Quick Window when Settings ›
// Links allows. Returns whether it was handled; if not, Chromium opens it as
// before.
bool MaybeOpenExternalLink(Profile* profile, const GURL& url, bool untrusted_launch);

#if BUILDFLAG(IS_WIN)
// Windows hands a link from another app over on a command line: a start's own, or a second start's passed to the running browser. StartupBrowserCreatorImpl calls
// these so that it follows Settings > Links as MaybeOpenExternalLink does on macOS.
// Whether Crescent opens this link, so the start leaves it out of its tabs.
bool TakesCommandLineLink(Profile* profile, const GURL& url, bool untrusted_launch);
// Opens a link it takes: after the current task, and once no session is being restored, beside the windows the start made.
void OpenCommandLineLink(Profile* profile, const GURL& url);
// A window of the Profile is open: a start that brought only links Crescent takes has none to make.
bool HasMainWindow(Profile* profile);
#endif

// Tells links.toml's rules (link_file_routes.h) every Profile's name as Profiles shows it, so a rule whose `profile` names none can be reported. Called when a
// window starts and whenever a Profile is added, renamed or removed.
void PublishProfileNamesForLinkRoutes();

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// Welcome can open the sign-in page, and Stripe's page for a Crescent Cloud
// plan, before any main window exists. Use the initiating Profile and keep
// this window out of automatic Archive.
BrowserWindowInterface* OpenQuickWindowForSignIn(Profile* profile, const GURL& url);
#endif

// Explicit context-menu navigation preserves the source Profile and link referrer policy.
bool CanOpenLinkInLittleCrescent(const GURL& link, const url::Origin& source);
void OpenLinkInLittleCrescent(Profile* profile, const content::OpenURLParams& params);
// A window can be made for this Profile now. The menu item is disabled without it:
// making a window for a Profile that no longer allows one (an administrator
// turned Private browsing off while a Private window is open) would end the browser.
bool CanOpenQuickWindow(Profile* profile);

bool IsQuickWindow(BrowserWindowInterface* browser);

// The global hotkey (Settings › Links, kQuickWindowHotkeyPref): a key combination that works from any app and opens a
// Quick Window on the Start Page, where typing opens the command bar. macOS and Windows (quick_window_hotkey_mac.mm, quick_window_hotkey_win.cc); one
// combination for the whole app, the one the Profile that set it last asked for. SyncQuickWindowHotkey registers
// what `profile`'s setting says (or removes it when it is the one that holds it and now says Off); whether the
// system accepted it (another app may own the combination) is QuickWindowHotkeyRegistered.
void SyncQuickWindowHotkey(Profile* profile);
bool QuickWindowHotkeyRegistered();
// What pressing it does.
void OpenQuickWindowFromHotkey(Profile* profile);

// The "Open in" button and Space menu after a popup window's location bar;
// hidden unless the popup is a Quick Window. UpdateQuickWindowBar refreshes
// it when the toolbar updates.
std::unique_ptr<views::View> CreateQuickWindowBar(BrowserWindowInterface* browser);
void UpdateQuickWindowBar(views::View* bar);

// The Profile badge and history buttons lead the Popup's editable address.
std::unique_ptr<views::View> CreateQuickWindowProfileBadge(BrowserWindowInterface* browser);
void UpdateQuickWindowProfileBadge(views::View* badge);
std::unique_ptr<views::View> CreateQuickWindowNavigation(BrowserWindowInterface* browser);
void UpdateQuickWindowNavigation(views::View* navigation);

// Steady-state rendering of the real omnibox.
void PaintQuickWindowAddress(gfx::Canvas* canvas, OmniboxViewViews* field, const LocationBarModel& model);

// Little Crescent's address drags the window (macOS; patch 0006, omnibox_view_views.cc): a left press on it while it is not being edited is held.
// Moved past the drag threshold, the window follows the mouse; let go without moving, the press is handed back and the address is edited as
// before (a click selects it all). HoldQuickWindowAddressPress: whether `event` was held (the field takes nothing of it). QuickWindowAddressDragged:
// for a drag, whether a press of `field` is held (the drag is then the window's). TakeQuickWindowAddressPress: for the release, the held press to
// handle first, once. DropQuickWindowAddressPress: the press ended another way (capture lost).
bool HoldQuickWindowAddressPress(views::View* field, BrowserWindowInterface* browser, const ui::MouseEvent& event);
bool QuickWindowAddressDragged(views::View* field, const ui::MouseEvent& event);
std::optional<ui::MouseEvent> TakeQuickWindowAddressPress(views::View* field);
void DropQuickWindowAddressPress(views::View* field);

// ⌘O (IDC_OPEN_FILE) in a Quick Window moves its page into the main window.
bool QuickWindowReservesCommand(BrowserWindowInterface* browser, int command_id);
bool QuickWindowHandlesCommand(BrowserWindowInterface* browser, int command_id);

}  // namespace crescent
