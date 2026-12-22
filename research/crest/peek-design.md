# Peek: design (backlog item 2)

Status: part 1 built 2026-11-19 (see `docs/implementation-status.md`, "Peek, part 1"). Source study: `research/crest/scans/sidebar-tabs.md` F1/F2 and
`page-tools.md` G4 (Crest is MPL-2.0; this is a reimplementation from behaviour, no code copied).
Arc settings observed in Arc ledger settings-parity.json (not distributed): links-05 "Shift-click opens Peek",
links-06 "Cross-site links in pins open Peek".

## What the user sees (part 1)

- **Opening a Peek.**
  - Shift-click a link opens it in a Peek. Chromium turns a plain Shift-click into
    `NEW_WINDOW` (`ui::DispositionFromClick`). ⌘-click and ⌘⇧-click keep making tabs.
  - A plain click on a link in a pinned tab or a Favorite that leaves the pin's site also opens
    a Peek. The site is the registrable domain of the pin's saved URL, and of its current URL
    when it has none. Links inside the site still navigate the pin, as now.
  - Each has a setting in Settings > Links, both on by default (as observed in Arc; the
    defaults are to be confirmed against Arc's own preferences during the real-data test).
- **The card.**
  - The page opens in a rounded card over the page area, inset about 5% each side. The rest
    of the page area is dimmed by a scrim.
  - A slim header shows the site's favicon and host, plus two buttons:
    - "Open as Tab" (⌘O): the page becomes a normal Today tab beside its source, without
      reloading;
    - Close (⌘W or Esc): the page is gone.
  - Clicking the scrim also closes it.
- **Belongs to its source tab.**
  - Switching to another tab or Space hides the Peek. Coming back shows it again, in the same
    state.
  - Closing the source tab, or the window, closes the Peek.
  - One Peek per source tab. A second Peek from the same tab, which can only come from the
    source page while the Peek is hidden, replaces the first.
- **Inside a Peek.** Links and `target=_blank` load in the Peek itself. A script popup
  (`window.open` with an opener, such as "Sign in with Google") opens as Chromium does, in a
  popup or tab of the window, so the opener link keeps working.
- **Not in part 1 (part 2 or later):**
  - growing from the link's rectangle, and dragging a link out into a live Peek (F2);
  - "Open Link in Peek" in the link menu;
  - a size setting, a dim setting, and "Test Peek";
  - Peek for links from Little Crescent (Quick Window) and from other apps.

## Arc's buttons, new-tab links and Split (2026-12-21)

Owner request, from Arc's Peek: a link that opens a new tab opens over the page instead, and is only in Today once the
person keeps it.

- **Every new-tab link.** A link or button that opens a new tab (a `target=_blank` link, or `window.open` from a
  click), from any tab and to any site, opens in a Peek.
  - The hook is `BrowserWebContentsDelegate::AddNewContents` (patch 0004). The Peek takes the new page as it is,
    and it loads there.
  - The rule is `DecideNewTabPeek`: a foreground tab, a user gesture, an http(s) page, and the setting
    `crescent.peek.new_tabs` (Settings › Tabs › Peek, `[peek] new_tabs` in settings.toml), on by default.
  - ⌘-click still makes a background tab in Today and keeps the focus where it is. ⌘⇧-click, which Chromium gives
    the same disposition as a plain click, still makes a tab too: ⌘ held when the page arrives tells them apart.
  - A popup (a sign-in window) and a new window stay as Chromium makes them.
- **The card.**
  - Arc's round buttons sit outside the card's top trailing corner, one under the other:
    - Close (⌘W, or Esc);
    - Expand (⌘O): Open as Tab, as before;
    - Split.
  - The card gives up width when its margin is too narrow for them.
  - The header has the card's own back, forward and reload at the leading side, and the site in the middle.
- **Split.** The Peek's page joins its source in a split view in Today (`PeekSplitFor`):
  - for a Today tab, a split of the two;
  - for a page of a split with room left, that split again, with the new page after its last pane;
  - for a pin or a Favorite, a copy of its page (its history, loaded again, as Duplicate does) at the top of Today,
    with the Peek's page beside it. The pin stays where it is, loaded, until the lifecycle unloads it, so the page
    is in memory twice meanwhile.
  - The button is off for a full split.

## Pieces

Revised after design review round 1 (Cursor), 2026-11-19. That review's findings are folded in
here and summarized in the log at the end.

1. **`crescent/peek_policy.h` (pure, tested in `sidebar_policy_smoke`).**
   - `PeekTrigger DecidePeek(const PeekLinkFacts&)` returns `kNone`, `kShiftClick` or
     `kLeavesPin`.
   - Facts for a Shift-click:
     - the disposition is `NEW_WINDOW`;
     - there is a user gesture;
     - `triggering_event_info` is `kFromTrustedEvent` (an untrusted synthetic Shift-click
       stays Chromium's popup path, with its blocker).
   - Facts for a pin's link, taken from `NavigationHandle`:
     - `IsInPrimaryMainFrame()`, `IsRendererInitiated()`, `WasInitiatedByLinkClick()` and
       `StartedWithTransientActivation()`;
     - not `IsFormSubmission()`, not `IsPost()`, not `IsHistory()`, not
       `IsSameDocument()`, and a reload type of `NONE`.
   - The page transition is not used: script navigations are `LINK` too.
   - The site is `GetDomainAndRegistry(host, INCLUDE_PRIVATE_REGISTRIES)`. When that is empty
     (an IP address or `localhost`), the host itself is the site. A non-http(s) target is
     never a Peek.
   - The settings, and whether the source is a pin or Favorite, are also facts.
   - The truth table goes in the smoke.
2. **Hooks (patch 0004).**
   - **Shift-click.** In `BrowserWebContentsDelegate::OpenURLFromTab`, before `NavigateParams`:
     `if (crescent::MaybeOpenPeek(browser_, source, params)) return source;`.
     - The Peek starts its own load.
     - Returning `source`, as the split branch does, keeps `WebContentsImpl::OpenURL` from
       reporting a new window (`DidOpenRequestedURL`).
     - Middle-click and ⌘-click never come here as `NEW_WINDOW`. A plain-click
       `target=_blank` comes through `CreateNewWindow` and stays a tab.
   - **A pin's link.** A `crescent::PeekNavigationThrottle` is added in
     `CreateAndAddChromeThrottlesForNavigation` after `MetricsNavigationThrottle`, which must
     run first.
     - `WillStartRequest` decides `kLeavesPin`.
     - On a Peek it posts `OpenPeek` and returns `CANCEL_AND_IGNORE` (`ERR_ABORTED`: no error
       page, and committed history stays).
     - The replay copies the URL, referrer, initiator origin and the initiator's navigation
       state. It does not copy the frame or the source SiteInstance. It is a new request.
   - Known and accepted: the page's `beforeunload` ran before the throttle. A pin that asks
     "Leave site?" asks before the Peek opens; Stay means no Peek. Pin restore
     (browser-initiated `LoadURLWithParams`), Back/Forward, reloads and same-document
     navigations never reach a Peek.
3. **Hosting, as a view in the browser widget (no second NSWindow).**
   - `ContentsContainerView` (one per page pane) gains a `crescent_peek_host_` child. It
     sits above `contents_view_` and the Read Anything overlay, below `contents_scrim_view_`,
     and its bounds are `contents_view_`'s. This is the pattern of Chromium's own WebView
     overlays in that class (AI overlay, actor overlay).
   - The host holds the `PeekView`: the scrim, and a card with a header and a
     `views::WebView`.
   - Focus and IME stay in the browser's key window, and ⌘W reaches the browser.
   - `PeekController`, per browser window:
     - keeps one Peek per source tab, keyed by `TabInterface`. It is closed when that tab
       is removed, or replaced (a stash discard swaps the WebContents), and when the window
       closes;
     - on an active-tab change, shows the active tab's Peek in the pane showing it and hides
       the others. A hidden Peek's WebContents is marked hidden, so media pauses as in a
       background tab.
   - The Peek's WebContents:
     - `WebContents::Create` with the source's Profile, not privileged
       (`InsertWebContentsAt` CHECKs that);
     - no tab helpers before promotion. `TabHelpers::AttachTabHelpers` is private and only
       adds a few helpers, and `TabFeatures` needs a tab.
     - The side-panel WebView pattern (`WebViewSidePanelView`) is the model: its own
       delegate, forwarding to the browser where that's right.
   - `PeekDelegate : content::WebContentsDelegate`:
     - `OpenURLFromTab` loads every disposition in the Peek;
     - `AddNewContents` (script popups with an opener) goes to the window's
       `BrowserWebContentsDelegate::AddNewContents`;
     - `PreHandleKeyboardEvent` forwards to the browser window (reserved keys: ⌘W, and ⌘O
       while a Peek shows);
     - `HandleKeyboardEvent` closes on an Esc the page didn't take, then forwards the rest;
     - `CloseContents` closes the Peek;
     - title and favicon changes repaint the header.
   - Missing until promoted (no tab helpers), documented:
     - permission, HTTP-auth and download prompts;
     - the password manager and autofill;
     - browser-dependent context-menu items;
     - find, since ⌘F finds in the pin under the card.
   - **Promote:**
     - `WebView::SetWebContents(nullptr)`;
     - keep the `PeekDelegate` alive through `TabStripModel::InsertWebContentsAt`, then
       destroy it. `Browser::SetAsDelegate` replaces it, and `TabModel` attaches the tab
       helpers and `TabFeatures`;
     - insert unpinned at an index outside any split: beside the source when it's an
       unpinned, unsplit tab; after a split's last pane; at the top of Today for a pin;
     - `ADD_ACTIVE | ADD_INHERIT_OPENER`, while the source is active;
     - `SetTabSpace(source's Space)` before the insert. The page keeps its document: no
       reload.
4. **Commands.**
   - ⌘W: `IDC_CLOSE_TAB` is a reserved command, so it reaches `chrome::ExecuteCommand`
     before the page. There `crescent::PeekHandlesCommand` closes the Peek showing for the
     active tab.
   - ⌘O: `IDC_OPEN_FILE` becomes reserved, and promotes, only while a Peek shows
     (`BrowserCommandController::IsReservedCommandOrKey` and `ExecuteCommand`). Otherwise
     it is the page's key, then File > Open, as now.
   - Esc: in `PeekDelegate::HandleKeyboardEvent`, after the page declined it, so a page's
     own modal closes first.
5. **Settings.**
   - Two Profile prefs, `crescent.peek.shift_click` and `crescent.peek.leaving_pins` (both
     `true`), registered with the other Crescent Profile prefs.
   - Settings > Links shows two switches in place of "Link previews and smaller windows are
     not available in this build". The note about smaller windows stays for Little Crescent.

## Risks and how they're met

- **A WebContents outside any tab strip.** Prompts that look up the tab's browser
  (`chrome::FindBrowserWithTab`) find none. Permission, HTTP-auth and download prompts and
  the password manager don't run for a Peek page in part 1. Promote it to use them; this is
  documented. Downloads still go through the Profile's download manager.
- **Full screen.** A page entering full screen from a Peek is refused in part 1.
- **Memory.** A Peek is never discarded by the tab manager. There is one per source tab at
  most, and closing the source or the window frees it.
- **Session restore.** A Peek isn't saved. Quitting with a Peek open loses it, as in Arc.
- **Cancelling the pin's navigation.** Only a real link click (`WasInitiatedByLinkClick`,
  with a transient activation, GET, not a form) is cancelled, so nothing a site relies on is
  cancelled. Its `beforeunload` has already run (see Hooks).

## Review log

- Design round 1 (Cursor grok-4.7):
  - Return the source from `OpenURLFromTab`, not the Peek, and require a trusted event.
  - The throttle keys on `WasInitiatedByLinkClick()` and the other handle facts, not on the
    page transition. It goes after `MetricsNavigationThrottle`.
  - The IP and `localhost` site fallback.
  - Host as a view in `ContentsContainerView`, not a child NSWindow (main-menu ⌘W routing,
    focus, IME).
  - No `AttachTabHelpers`. Promote ordering and the insertion index, which must stay
    unpinned and outside splits.
  - ⌘O reserved only while a Peek shows.
  - Esc after the page.
  - Close a Peek on tab replace as well as removal.

## Tests

- `sidebar_policy_smoke` `Peek` group: the truth table, including:
  - Favorites;
  - a pin without a saved URL;
  - a subdomain on the same registrable domain;
  - IP hosts and `localhost`;
  - non-http targets;
  - the settings off;
  - a Peek source.
- QA build, live:
  - Shift-click a link: a Peek opens.
  - ⌘O promotes it without a reload (the page's state, such as a scrolled position or typed
    text, is kept).
  - ⌘W and Esc close it.
  - Switching tabs hides it, and switching back shows it again.
  - A pin's cross-site link opens a Peek, and its same-site link navigates the pin.
  - A `target=_blank` link inside the Peek stays in the Peek.
  - Both settings work when turned off.
  - Closing the source tab closes the Peek.
- Regression: the runtime, Profile, no-AI and extension-shortcut smokes; onboarding QA.
