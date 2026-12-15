# Crest → Crescent port plan, draft 6: AGREED (review rounds 1–5)

Round 5 verdict: "I would AGREE to the rest of the plan with E1 held as design-only."
E1 is therefore design-only below; everything else is the agreed implementation order.

Round 1 verdict was DISAGREE (scope too large; E1 destructive; E4–E7 lacked a
compatibility contract; U7 needs sidebar architecture first). Draft 2 accepts every
item-level change from round 1 and re-cuts the work into a sequence of PRs. Reviewer
findings adopted verbatim as acceptance criteria are marked (R1).

Excluded outright (not owner choices): WebKit/dual engine, built-in AI, Crest
heraldry/SwiftUI shell/iCloud sync architecture. (Password-source decryption was
also excluded here; the owner reversed that on 2026-11-16, and saved passwords now
import on request: `chromium/crescent/login_import.h`.)
Owner decisions (not built): proprietary codecs + ffmpeg Chrome branding; Widevine;
web push off; Reporting/NEL off (`enable_reporting=false`); on-device translation;
built-in content blocker.

## Status of the branch (feature/crest-parity-foundation, nothing built yet)
Committed: E11 hygiene (f0228c9); cleanup-helper --user-data-dir (fcc66b2); U1+U2 with
sidebar_policy_smoke (b20bbc8); U9 Reduce Transparency / Increase Contrast (9389142).
Per round 2 the UI commits move to their own stacked PR (below).

## Resource gate (applies to every PR below)
Builds run only through tools/build-chromium.py with its floors (17 GiB start, 16 GiB for a
verified ≤100-action plan, 15 GiB running stop). The disk has ~11 GiB; the owner must free
space (cache commands given). No second out dir, no release/LTO build, -j ≤ 6, packaged QA
apps deleted after install. Until the gate passes, PRs stay draft and say "not built".
The wrapper gains the missing smoke targets (sidebar_policy_smoke, favicon_import_smoke).

## PR 2 — Foundation (draft until built)
1. Capacity gate check; compile the Nov 15 baseline (sidebar_header_smoke,
   favicon_import_smoke, workspace_registry_smoke, chrome) and fix failures.
2. E11 hygiene (done). 3. Cleanup-helper isolation (done) — live check: resolved
   user-data dir of the helper and the clone cleanup location, before any live QA.
4. Live baseline QA on a throwaway --user-data-dir.
5. E10 hook in ChromeBrowserFieldTrials::RegisterFeatureOverrides() for ordinary
   defaults; hard no-AI gates unchanged. 6. E2 CT: enable via the hook (use-default is
   replaceable; explicit --enable/--disable-features keep precedence, documented and
   tested for none/use-default/enable/disable). Verification claims limited to: feature
   state in the packaged app; deterministic verifier fixture for public-root/no-SCT
   rejection, local-root exemption, and log data just under vs at 70 days (at the
   boundary staleness bypasses CT rejection; expected results stated per case) if a cert_verifier
   unit-level fixture is buildable within the disk budget, else stated as unverified.
   Live component-update delivery stated unverified.

## PR 3 — Keychain namespace (E1): implemented 2026-11-18
Design agreed in its own review (rounds 6–10) and implemented as
`research/crest/keychain-namespace-design.md` describes: Crescent builds keep their key under
their own keychain item, chosen at startup from records in the user-data directory, and every
case the records can't settle stops with an alert before anything encrypted opens. Step A
below ("legacy" for every directory) is superseded: a fresh directory gets the build's own
item. The original requirements, kept for reference:

Agreed in round 5: the rest of the plan proceeds; E1 is held as design-only until its own
design review passes. Settled so far: deferring keychain-loss resilience is legitimate
(deleted or denied items keep stock Chromium behavior); Step A records "legacy" for every
directory, fresh installs included. Open requirements (rounds 3–5), all acceptance
criteria for the design:
- No new wrong-key path: an existing directory whose namespace records were lost or
  conflict must not fall back automatically. A recovery / stop-startup decision is taken
  before any encrypted store (cookies, Login Data, Web Data, tracked prefs) initializes.
  "Sidecar wins" is not a sufficient conflict rule.
- Records exist before key acquisition. Chromium constructs KeychainKeyProvider and starts
  acquisition (browser_process_impl.cc) before the first Profile is created
  (chrome_browser_main.cc), so Profile Preferences cannot be a pre-acquisition record. Two
  synchronously written records (sidecar + Local State pref, or sidecar + a separate
  manifest) suffice; Preferences may only be a later backup read by an early JSON pass that
  covers custom Profile directories.
- Persistence failure aborts startup before consumers initialize; it never publishes an
  empty or unavailable encryptor.
- Fresh-directory test as in draft 5 (original Local State NO_FILE, successful
  enumeration, only pre-acquisition entries).
- Backlog design "keychain loss resilience" keeps round 4's requirements.

## PR 4 — Build configuration (E3)
`tools/build-chromium.py --update-args`: guarded in-place args change (prints old/new
diff, requires the full start floor and an explicit flag, keeps the out dir, records the
previous args in build/), then `disable_fieldtrial_testing_config=true`,
`use_official_google_api_keys=false`, empty key/client args,
`enable_hangout_services_extension=false`. One budgeted rebuild.

## PR 5 — Sidebar polish (stacked on PR 2): U9, U1, U2 (already committed)
Round 3 fixes landed (15b66cd): synthesized-event provenance instead of exit-point
matching; every folder's kept set updated on every pass (nested case tested); folder
popups use the warm delay while another is open, ignore synthesized enters, and a pending
hover resumes after a rebuild (the hovered folder's new row restarts it and opens only if
the pointer is still inside); Reduce Transparency also replaces the facet fill. Kept-tab
state lives on the panel (per window), the Favorites preview controller is a singleton;
folder popup timers still live on the row; c18998b hands a rebuild only a hover that was
actually pending, with its original deadline; after an ignored synthesized enter the first
real move arms the hover (Favorites via SitePreviewMoved from TabView::OnMouseMoved); the
every-folder pass moved into collapsed_folder_policy.h UpdateKeptTabs and is smoke-tested
there. 164eb10 (round 5): an unrelated folder pref change closes an open popup but keeps
a pending hover whose folder stays valid; a carried-over hover that comes due before the
new row is laid out waits up to 10 frames for real bounds. Event-dispatch behaviour
itself stays live-QA only. Live QA covers
rebuild while hovered, collapse from another window, Space switch, tab close/move and
unload while collapsed.

## PR 6 — Truthful protection and privacy defaults
E4 truthful Safe Browsing capability (UI + prefs + settings page, existing profiles,
FSA/download local checks kept, SCT auditing off separately). E5 defaults (ping,
alternate error pages; RWS and canMakePayment with documented costs; user prefs kept;
preloading decision recorded against E7). E6 one commit per service (network time,
intranet detector, update/active-day pings only, autofill server communication with
documented query loss, ListAccounts only after caller audit) and a component-by-
component policy table (Zxcvbn etc. kept). Privacy contract `docs/privacy.md` with a
service inventory (R1 Missed #2).

## PR 7 — Network policy
E7 observation first (NetLog category/count capture, annotation diff tool), then
classification with Crescent's own allowlist (Web Store install helpers, GCM, omnibox
suggest, `crescent_live_folder`, extension update + content verification, component
redirects), allow/deny fixture tests, then enforcement.

## PR 8 — Extension compatibility
E8 MV2 runtime (`extensions/browser/manifest_v2_handler.cc`) plus importer
eligibility (`extension_import_plan.cc:73`), unavailable-package reporting.
E9 native-messaging fallback in `launch_context_posix.cc` (documented dirs, fixed
order, no fall-through past an invalid manifest), synthetic echo-host tests; no vendor
compatibility claim.

## PR 9 — Notices, keyboard, command bar
U6 notices on Chromium's toast infrastructure (informational only). U5 "Use Both"
with this event routing: record the first press before forwarding it to the page; if
that same event comes back unhandled, cancel the hint and run the command as today; a
genuine second press within 2 s is consumed before forwarding and runs the command; late
returns of the first event are matched and never execute twice; auto-repeat ignored;
state reset on page/focus/navigation change; Cocoa command dispatcher and BrowserView
paths both covered; the boolean website-priority pref migrates to a versioned tri-state;
Cmd+D, extension commands, text editing and IME unchanged.
U4 in three commits: catalog + Space/folder rows with real availability; destination
modifiers (no Quick Window promise); Profile-local learning (off in OTR) and
provider-aware deletion.

## PR 10 — Residency; PR 11 — Import breadth
U3 Keep Loaded / Unload on `DiscardEligibilityPolicy`: manual Unload must not use the
EXTERNAL reason's early-eligible path blindly; Keep Loaded persists in tab session data
and covers automatic discard, freezing and Crescent stashing; protected regardless:
capture, PiP (including paused), playing media, forms/beforeunload, every visible split
pane; explicit Unload beats Keep Loaded only when the user picks it on that tab; no claim
that OS process termination is prevented.
U10 (gate: no PR may declare complete import parity or release acceptance until split
structure survives import; the pinned-split-to-folder conversion stays visibly marked
incomplete in the import review and docs) table-driven Chromium-family sources centralising identity across import,
capture, favicons, picker and onboarding; explicit unsupported states.

## PR 12 — Floating sidebar; PR 13+ — Sidebar model, then pager
U8 on `vertical_tab_strip_region_view.cc` hover machinery, no reparenting. Built
2026-11-17 (`crescent/floating_sidebar*`; status doc "Floating sidebar"): edge
reveal, retreat, the strip's hover locks; the dock/undock morph and full-screen
video are not included. PR 13 built 2026-11-17 (`crescent/sidebar_outline.h`;
status doc "Pinned outline"): one ordered pinned outline with folders placed
among pins, Arc import order kept, per-folder rebuilds; virtualization (A2) and
pinned splits are not included; virtualization (A2, `crescent/sidebar_visible_band.h`) built
2026-11-17; pinned two-page splits at the top of a Space import as split views (2026-11-17;
splits in folders too since; splits of three or four pages stay folders). U7 pager, first part, built
2026-11-17 (`crescent/space_pager_policy.h`): one-to-one tracking, Arc's settle curve, wrap; part 2:
Favorites held still and a backdrop crossfade; part 3: neighbour content (Space pictures, across
Profiles too) and the backdrop blended toward the neighbour's look while dragging. Then the
unified outline/per-list diffing/virtualization (also fixes import interleaving and
the split-to-folder conversion conflict), then U7 pager on presentation layers.

## Later backlog
Keychain loss resilience (round 4 requirements: tracked-pref preservation through load,
serialization and shutdown; cookie store deferral with retry/rebinding or disconnected
in-memory store; unavailable status through the crypto delegate).
Peek (part 1 built 2026-11-19: Shift-click and a pin's cross-site links open a card over the
page, ⌘O makes it a tab, `crescent/peek.h`; size and dim settings built 2026-11-23; growing from the link built 2026-11-23; left:
link drag, the link menu entry), Quick Window + link routing + global hotkey (part 1 built
2026-11-19: links from other apps open in a Quick Window, ⌘O or "Open in" moves them into a
Space, `crescent/quick_window.h`; part 2 built 2026-11-19: link routing rules in
Settings › Links send matching links to a Space, `crescent/link_routing.h`; part 3 built 2026-11-23: back/forward,
closing an idle window into the Archive, a global hotkey; part 4 built 2026-11-23: a Space remembered per site, from the Space arrow beside "Open in"), ⌃Tab switcher (part 1
built 2026-11-19: tap for the last tab, hold for five recent-tab cards, `crescent/tab_switcher.h`;
page previews built 2026-11-23; live refresh built 2026-11-23), zone drag-and-drop (part 1
built 2026-11-17: tabs drop on folders and Space icons, `crescent/sidebar_drop_resolver.h`;
part 2 built 2026-11-18: pins and folders drag out of folders, with refusals,
autoscroll and Esc, `crescent/sidebar_row_drop.h`; part 3 built 2026-11-18: a tab
dropped on a pin makes a folder; left: refusals and autoscroll for Chromium's tab
drag, the landing animation),
3–4 pane splits (part 1 built 2026-11-19: up to four pages in a row, Add to Split View,
pair-local dividers, a closed page keeps the rest, restore; `crescent/split_layout.h`; move left/right
built 2026-11-23: the tab menu's Move Left / Right in a split of three or four; saved widths built 2026-11-24:
divider positions of a split of three or four kept in the Profile; left: 2×2 grid, drag into a split),
bulk multi-select (part 1 built 2026-11-19: the tab menu's Copy Links, Move to Folder or
Space, Keep Loaded and Unload act on the whole selection, all or nothing,
`crescent/bulk_tabs.h`; part 2 built 2026-11-23: Archive N Tabs; part 3 built 2026-11-23: ⇧-click in sidebar order, pins in folders take ⌘/⇧-click, ⌘-click on a folder selects its pins), Now Playing (part 1
built 2026-11-19: a sidebar card for a page playing off screen with Pause/Play, Mute, Close and
Go to tab, `crescent/now_playing_policy.h`; part 2 built 2026-11-19: artwork, previous and next
track, picture-in-picture, Pause for a muted page; part 3 built 2026-11-19: up to three cards
from every window of the Profile; part 4 built 2026-11-22: seeking, Pause for a page muted
before it played, cards for pages in partly covered windows), Start Page (part 1 built
2026-11-22: a new tab shows a page in its Space look whose field opens the command bar for that
tab, `crescent/start_page_policy.h`; part 2 built 2026-11-23: Favorites or recent pages under the field and
a Settings choice of new tab page; left: tiles that follow history while the page is visible), Getting Started (part 1 built 2026-11-22: a Getting Started tab with
three chapters and a practice window, opened after onboarding, from the command bar and from
Settings, `onboarding/guide.*`; completion summary built 2026-11-22 on onboarding's last
step; the fourth chapter "In your sidebar" built 2026-11-23: six items that tick from the real
sidebar),
onboarding Spaces step (built 2026-11-22: suggestions and named Spaces with icons, added in one
write, `crescent/onboarding_spaces.h`; a colour for each Space built 2026-11-23), Appearance
expansion (part 1 built 2026-11-22: Settings › Appearance › Page with the page frame, a
rounded card, square card or edge to edge, and the default page zoom, `crescent/page_frame.h`;
part 2 built 2026-11-23: Favorites per row and dimming tabs that aren't loaded,
`crescent/tab_appearance.h`; part 3 built 2026-11-23: sidebar on either edge, tab size and spacing, a live
preview, a Reset on each row), theme-editor Undo/Shuffle/Reset (built 2026-11-22: Undo with ⌘Z,
40 steps, a drag or quick keyboard steps as one; Shuffle as one step; Use Profile Theme in
the editor and the Space menu, `crescent/look_history.h`; part 2 built 2026-11-23: preset
previews as mini sidebars and the look's colours named by what they paint, `crescent/theme_slots.h`), visual
import review (part 1 built 2026-11-23: a tickable tree of each source Profile beside an "In Crescent"
mini sidebar, what stays behind in sentences, what was left out remembered for the next import,
`crescent/import_review.h`; a look per Space in the review built 2026-11-23), round-trip export/import (part 1 built 2026-11-22: export v2 with an export id,
Favorites and the theme, read back as the import sheet's Crescent source into a Profile with
its Spaces, looks, folders, pins, open tabs, theme and settings, `crescent/crescent_export.h`;
Archive built 2026-11-23 (`crescent/archive_export.h`: records in the export, kept by the Profile an import makes, shown and restored in the Archive panel); part 2 built 2026-11-22: Export Bookmarks as a Netscape bookmarks file, and
pins an import hasn't made yet in both exports), release builder + signed updates (gates
before any release), lite-tarball source (fetch, verify and safe extraction built 2026-11-23, `tools/fetch_chromium_tarball.py`; left: a build from it), splitting patch 0004, keyword search
scopes (part 1 built 2026-11-22: Tab-to-search with a pill in the command bar, @tabs, @history,
@bookmarks, @spaces and @actions, Google Web results without AI Overviews,
`crescent/command_bar_scope.h`; SafeSearch for Google, Bing and DuckDuckGo and a private-window engine built 2026-11-23;
"no AI" options for other engines built 2026-11-23: DuckDuckGo's no-AI site and Brave's summary=0; Bing has no address switch), Capture Page (part 1 built 2026-11-22: Shift+Cmd+2 copies a dragged area and
Copy Full-Page Capture the whole page, from the page's own surface, with a notice,
`crescent/page_capture.h`; portrait capture built 2026-11-23: a card with the Space's gradient, saved through a Save panel), deceptive download names (built 2026-11-22:
the Library shows names without bidi controls or invisible characters and keeps the extension in
view, and a file that runs or installs something but is served as a document is held as
dangerous, `crescent/download_names.h`),
per-window pins (part 1 built 2026-11-22: a window the person opens starts with unloaded copies
of the pins of the Profile's window with the most pins, `crescent/window_pins.h`; part 2 built
2026-11-23: windows keep their pins in step, a copy says "In another window" while its page is open
elsewhere, and a new window gets the Profile's pins when every window was closed; left: pin order
across windows, a pin dragged into another window).
Plan files `plan.json`/`plan.html` updated together when accepted.
