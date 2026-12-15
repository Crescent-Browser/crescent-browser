# Crest scan: page tools, navigation, search and miscellany

Scope: page tools, command palette and omnibox, search providers, shortcuts, find, capture, media and PiP, downloads, history, Reader, translation, zoom, notices, developer tools, agents, share and Dock plug-ins, sync and handoff, accessibility and localization. Sidebar/tabs, Spaces/look, the engine and security are covered by other scans. Where this file mentions them (Peek, Ctrl-Tab, ad blocking), it only notes how they meet these features.

Sources read: Crest `README.md` (Page tools onward), `CHANGELOG.md` (all of it), every `HelpCenter/docs` guide (the `Website/guides/*` pages are rendered copies of the same text), `CrestShared/Features/{Navigation,SearchProvider,BrowserShortcuts,ReaderMode,PageTranslation,Notices,Utilities,StartPage}`, `CrestAgents`, `CrestAgentHelper`, `CrestShareExtension`, `CrestDockTilePlugin`, and the relevant parts of `CrestMac`, `CrestShared/Infrastructure/PageActions` and `CrestCore/src/CrestCore/Domain/Palette`.

For Crescent: `docs/implementation-status.md` (2026-11-13), `chromium/crescent/*` (mainly `command_bar.cc`, `command_bar_rank.h`, `settings_shortcut_catalog.h`, `settings_shortcuts.cc`, `keyboard_parity.cc`, `library_views.cc`, `link_copy.h`, `shared_quotes.cc`, `settings_view.cc`, `settings_features.h`) and the `chromium/patches/*` file lists.

Crest is MPL-2.0. Every sketch below describes behaviour and architecture only, so it can be re-implemented in Chromium C++/views or WebUI without copying Crest code.

Legend: **have** = Crescent ships it (often as stock Chromium). **partial** = it exists but is clearly weaker or unverified. **missing** = it doesn't exist. "Stock" means inherited from Chromium 157 and not removed.

---

## 1. Crest feature checklist

### 1a. Command palette / omnibox

| Feature | Crest | Crescent |
|---|---|---|
| One field for address, search, tabs, pins/saved, history, actions | Cmd-L / click address; finders for open tabs, recent tabs, saved, folders, archive, history, Spaces, settings pages, commands, paste (`CrestCore/.../Domain/Palette/Finders/*`) | **partial**: `command_bar.cc` merges AutocompleteController (history, bookmarks, shortcuts, search, keyword, builtin) with tabs, pins and **8 actions** (`Actions()` at about line 246). No Spaces, folders, archive or settings-page rows |
| Recent tabs before typing; Return goes back to the previous tab | yes, with section order set in Settings | **have**: zero state shows up to 4 recent tabs, 2 local zero-suggest results, 3 pins and 2 actions (`AppendZeroStateRows`) |
| Top Hit lead rules (calculation, then inline completion, then learned habit, then a strong place) | `PaletteLeadRule.cs` | **partial**: score merge in `command_bar_rank.h`; typed URLs lead; no learned-habit rule |
| Inline address completion (host without www, then path segment after `/`) | `Palette.Completion.cs` | **have**: Chromium inline autocompletion; Tab/Right/End accept it |
| Learned choices per Space ("you picked X for 'gi' twice"), on-device, Clear Learned Choices | `PaletteMemory.cs` (frecency halves every 30 days; picks forgotten after 90 days) | **missing in practice**: the `kShortcuts` provider is on, but the bar never reports selections to ShortcutsBackend or the OmniboxLog, so nothing it picks is learned (no `OnOmniboxOpenedUrl`/OmniboxLog anywhere in `command_bar.cc`) |
| Open-with modifiers (Cmd = background tab, Shift-Cmd = new tab, Shift = split, Option = Quick Window), with the selected row showing the destination | yes | **missing**: `Navigate()` always uses CURRENT_TAB or NEW_FOREGROUND_TAB |
| Shift-Delete removes a history result or forgets a learned pick | yes | **missing** |
| Ctrl-N/P, arrows, Option-Up/Down to jump sections | yes | **partial**: Ctrl-N/P and arrows only; no sections |
| Section headers vs Blended; per-section counts and order; "Show match reasons" | Settings → Search (`PalettePreferences.cs`, `PaletteReason.cs`) | **missing**: one flat list |
| Run any command by name or initials ("tsv" = Toggle Split View) from the same catalog as menus and shortcuts | `BrowserMacCommand.swift`, about 60 commands; `CommandFinder.cs` | **partial**: 8 hard-coded actions with aliases; the 60-command `settings_shortcut_catalog.h` isn't used by the bar |
| `@tabs @history @saved @actions @spaces` scopes | `ScopeFinder.cs` | **partial**: KeywordProvider is on, but starter-pack rows are filtered out (`IsPresentable` drops `kStarterPack`) and there's no scope chip UI |
| Tab-to-search provider chips (`g`, `ddg`, `yt`, `w` + Tab; `$yt `), provider icon/colour pill, provider-only suggestions | `BrowserCommandPaletteProviderChips.swift`, `BrowserSearchProviderPill.swift`, `SearchProviderSpaceTrigger.cs` | **missing in the bar**: Tab only accepts the inline completion. The stock omnibox keyword mode isn't reachable from the bar |
| Calculator (`24*7`, Return copies the answer) | `Calculation.cs` | **missing** (local); only Google's remote answers, which the bar doesn't present |
| Paste and Go row when the palette opens with a URL on the clipboard | `PasteFinder.cs` | **missing**: `kClipboardUrl` is explicitly filtered out |
| Settings pages as results | `SettingsPageFinder.cs` | **missing** (only a "Settings" action) |
| Palette inside Quick Window; the start page embeds the palette | `BrowserStartPageCommandPalette.swift` | **partial**: Cmd-T opens the bar over the window (Arc-like), but the stock NTP is still reached after onboarding (status doc open issue) |
| Search suggestions optional, never in private windows | yes | **have**: Chromium prefs; remote zero-suggest is disabled in the bar |

### 1b. Search providers

| Feature | Crest | Crescent |
|---|---|---|
| Built-in engines, websites (YouTube, Wikipedia, GitHub, Reddit, Amazon) and AI assistants with shortcuts | `CrestCore/.../Contracts/Search/*` | **partial**: Chromium TemplateURLs and site search; AI/"ask" engines excluded by policy (`is_ask_type()` filter) |
| Per-provider options that rewrite the query URL (Google *Hide AI Overviews*, SafeSearch, Exact Words; DDG *Hide AI*; Brave *Hide AI Answers*; region/market) | `SearchProviderOption.cs` | **missing**. This fits Crescent's no-AI stance well |
| Add provider with name, several shortcuts, URL and brand colour; Restore Defaults | `CustomSearchProvider.cs` | **partial**: chrome://settings/searchEngines (no colour, one keyword each) |
| One default for every Space, a Space's own override, a separate private-window default | Settings → Search, Space → Browsing | **partial**: per-Profile default in native Settings; no per-Space or private-window default |
| Full-colour provider logos in the palette and menus | `BrowserSearchProviderArtworkRenderer.swift` | **partial**: favicons |

### 1c. Keyboard shortcuts and menus

| Feature | Crest | Crescent |
|---|---|---|
| Whole-catalog shortcut editor: search, record, conflicts, clear, reset | Settings → Shortcuts | **have**: 41–42 command editor with recording, conflicts, unassign and reset (`settings_shortcuts.cc`) |
| Three-way website priority: Prefer Crest / **Use Both** (the page gets it first; press again within 2 s and Crest runs it, with a "Press ⌘S Again to…" notice) / Prefer Website | `ShortcutPreference.cs`, `CrestMac/App/Shell/BrowserMacPageKeptShortcut.swift` | **partial**: two-way `browserPriority` bool (`settings_shortcuts.cc:125`) |
| A text-editing key given to a command still works for text fields (Cmd-Z) | yes | **unknown**; not seen in the code |
| Function keys bindable alone | yes | **unknown** |
| A global hotkey from any app (New Quick Window) | `BrowserMacGlobalShortcut.swift` | **missing** |
| Shortcuts follow keyboard layouts that change under Command | changelog 0.9 | **have**: Cocoa menu key equivalents |
| Every menu item shows an icon; one command catalog drives menus, keys and palette | `BrowserMacCommand.swift` | **partial**: catalog shared by Settings and keys, not by the bar; menus are stock Chromium |
| Extension shortcuts page linked from Settings | yes | **have** (status doc QA23) |

### 1d. Page tools

| Feature | Crest | Crescent |
|---|---|---|
| Find in page with match count, Cmd-G / Shift-Cmd-G | `CrestShared/Features/Browser/Components/BrowserFindBar` | **have** (stock); Crest's isn't better |
| Find gives keyboard focus back to the page on close | yes | **have** (stock) |
| Zoom in/out/actual, default zoom 50–300 % | `PageActions/Zoom` | **have** (stock, chrome://settings) |
| Transient zoom-percentage notice at the top of the window | `BrowserNotice.pageZoom` | **partial**: the stock zoom bubble anchors to the location bar, which Afterglow hides; check that it still appears |
| Copy page link (Shift-Cmd-C) | yes | **have, better**: Copy *Clean* URL strips trackers (`link_copy.h`) |
| Copy link as Markdown | yes | **have, better**: clean link plus escaping |
| Copy quote / text-fragment link | no | **Crescent only** (`shared_quotes.cc`) |
| Share page (system share sheet) | yes | **have**: Share in the copy toast |
| Print, Export as PDF, Save Web Archive (.mhtml), Open File | yes | **have** (stock Print, Save Page As MHTML, Open File; PDF via the print dialog) |
| Reload from origin, stop | yes | **have** |
| Reader | WebKit pages only | **have**: Chromium Reading mode side panel (stock; not checked against the no-AI work) |
| Whole-page **on-device** translation (Apple Translation) in Chromium, plus translating a selection, auto-translate, Show Original, Shift-Cmd-L toolbar | `PageActions/Translation/*`, `Features/PageTranslation/*` | **partial**: stock Chromium Translate (server-backed) plus Crescent's "Reset translated-site prompts" |
| **Capture Page** (Shift-Cmd-2): drag a region, copied as an image; Copy Full Page Capture; Portrait capture on a gradient | `BrowserDeveloperCaptureTools.swift`, `BrowserPage.swift:642-720, 912-990` | **partial**: ⇧⌘2 maps to `IDC_SHARING_HUB_SCREENSHOT` (`settings_shortcut_catalog.h:59`); no Crescent-owned overlay; full-page and portrait missing; whether this works on 157 isn't verified |
| Link hover destination preview | `BrowserLinkHoverPreview.swift` | **have** (stock status bubble) |
| Native navigation-failure page (retry, back, details, proceed, suggestions) | `Features/Navigation/*` | **have** (stock net error page) |
| Search selected text in a new tab | yes | **have** (stock) |
| Open link in another Space's session (Quick Window) | yes | **missing** (Spaces scan) |

### 1e. Developer tools

| Feature | Crest | Crescent |
|---|---|---|
| Developer toolbar that turns on by itself for localhost / private IPs / `.local` / `.test` / file URLs; Shift-Cmd-I on any site | `PageActions/Developer/URL+LocalDevelopment.swift`, `CrestMac/.../BrowserDeveloperToolbar/*` | **missing** ("Developer Mode remain[s] unimplemented") |
| Viewport presets (phone, desktop) and custom size inside the window | `BrowserDeveloperViewportMenu.swift`, `BrowserDeveloperCustomViewportFields.swift` | **partial**: DevTools device mode only |
| Toolbar shortcuts to Console, Network, Elements; editable full dev URL; copy link; site settings | `DeveloperPanel.swift` | **partial**: DevTools commands in the catalog |
| DevTools toggle (Opt-Cmd-I closes it again) | yes | **have** |

### 1f. Media

| Feature | Crest | Crescent |
|---|---|---|
| **Now Playing sidebar card**: artwork, play/pause, prev/next, mute, volume, live audio-spectrum bars, a deck of several sessions, jump to the playing tab, hide | `CrestShared/Features/SidebarWidgets/Components/BrowserNowPlayingSidebarWidget.swift`, `Application/MediaSessions/*` (`BrowserAudioSpectrumFeed`) | **missing**: stock Global Media Controls toolbar button only, hidden with the toolbar in Afterglow |
| macOS Now Playing / media keys | `BrowserSystemNowPlayingCoordinator.swift` | **have** (stock Chromium `NowPlayingInfoCenter` integration) |
| Automatic PiP when switching tabs | yes | **have**: `crescent.automatic_picture_in_picture`, patched `auto_picture_in_picture_tab_helper.cc` |
| Return from PiP to the original tab and window | yes | **have** (stock "back to tab") |
| Tab sound / mute badges, sharing badges | yes | **have** (stock tab alert indicators; check the vertical-row rendering) |
| Share one tab with its audio | yes | **have** (stock) |

### 1g. Downloads, history, archive

| Feature | Crest | Crescent |
|---|---|---|
| Downloads list: status, failures, blocked automatic downloads, filter by phase, file-kind icons | `Features/Utilities/*` | **have**: Library Downloads plus Media grid, thumbnails, open/reveal/delete/remove (`library_views.cc`) |
| Pause / resume / cancel | yes | **have** (`library_views.cc:242`) |
| Drag a finished download to Finder or another app | `View+BrowserDownloadFileDrag.swift` | **missing in Library** (stock download bubble supports it) |
| "Downloaded *file*" notice, and a download icon that flies from the page to the downloads button | `BrowserNotice.downloadFinished`, `CrestMac/Features/Downloads/Feedback/*` | **partial**: hover popover on the archive-box button; no flight or notice |
| Per-Space download folder and Ask | yes | **partial**: per-Profile selector |
| History panel in the sidebar utility switcher, with time sections and filters (today/week…), search, Clear History; Cmd-F searches the open list | `BrowserUtilitySurface.swift`, `BrowserUtilityListFilter.swift` | **partial**: stock chrome://history; Library rail has no History |
| Archive with reason filter and restore | yes | **have** (Library Archived Tabs, filters by reason and Space) |
| Retention 1 day to Forever separately for History / Archive / Download records | yes | **partial**: archive capped at 1000 entries per Profile |
| Shortcuts for History/Archive/Downloads toggle the list open and closed | yes | **partial**: Library opens; toggling not verified |

### 1h. Notices, accessibility, localization

| Feature | Crest | Crescent |
|---|---|---|
| One top-of-window notice system for copy, zoom, download done, site data cleared, press again, failure; at most one undo action; time on screen scales with reading length; separate VoiceOver label | `CrestShared/Features/Notices/*` | **partial**: Crescent's patched ToastController ("Copied Current URL" with Share) |
| Honours Reduce Motion, Reduce Transparency and Increase Contrast (opaque material, stroked outline, animations dropped) | across views, e.g. `BrowserLinkHoverPreview.swift`, `BrowserUtilityFanControl.swift` | **missing**: no `PrefersReducedMotion`, forced-colours or contrast checks in `chromium/crescent` |
| VoiceOver labels and identifiers throughout | yes | **have**: about 137 accessible-name calls; AX tested in QA |
| Localization | en, with partial `ar` (`Localizable.xcstrings`, 2,755 keys) | **partial**: Crescent strings are English; Chromium locales fall back |

### 1i. Navigation surfaces and links (overlap with the sidebar/tabs scan)

| Feature | Crest | Crescent |
|---|---|---|
| Peek (overlay preview, promote with Cmd-O, drag a link to Peek, choose the modifier-click, auto-Peek from pins, size, dim behind) | `CrestMac/Features/TransientBrowsing/*`, `Infrastructure/WebKit/LinkDrag/*` | **missing** |
| Quick Window (Little Arc) for external links, back/forward, extensions, palette in place, global hotkey, auto-archive 1–24 h, remember Space per site | `CrestMac/Features/QuickWindow/*` | **missing** |
| Sign-in popups (Sign in with Google/Apple) shown as a Quick Window tied to the opener | yes | **have** (stock popup windows; plain) |
| Link Routing (Air Traffic Control): ordered Contains / Is Exactly rules → Space | `CrestCore/.../Contracts/Links/LinkRoute*.cs`, `Application/Device/Queries/RouteExternalLink.cs`, `Features/Settings/BrowserPlatformLinkRouteEditor` | **missing** ("routing" remains) |
| Ctrl-Tab MRU switcher with previews | `CrestMac/Features/RecentTabSwitcher/*` | **missing** ("recent-tabs switcher overlay" unimplemented) |
| Two-finger swipe back/forward | engine | **have** |

### 1j. Platform and other

| Feature | Crest | Crescent |
|---|---|---|
| iCloud sync of Spaces, tabs, folders, splits, appearance, history and archive; Pull from iCloud | `CrestMac/Infrastructure/CloudSync` | **missing** (Hub storage component only; "Account/Hub sign-in and sync are not implemented") |
| Handoff (NSUserActivity) | no | n/a |
| iOS share extension that sends a link to the browser | `CrestShareExtension/*` | n/a (no mobile app) |
| Dock tile plug-in, so the custom app icon shows while the app isn't running | `CrestDockTilePlugin/CrestDockTilePlugin.swift` | **missing**: icon changes only while running |
| Local MCP server for coding agents (Space-scoped, approval by code signature, tab badge, agent pointer, Stop bar, Stop All, no passwords or cookies) | `CrestAgents/*`, `CrestAgentHelper/*`, `CrestMac/App/Agents/*`, `CrestMac/Infrastructure/Agents/*` | **missing** (raw CDP only via flags) |
| Web/extension notifications in Notification Center, per-Space permissions | yes | **have** (stock, with lazy service start patch) |
| Asks whether to reopen pages after a crash during restore | yes | **have** (stock "Restore pages?") |
| Sparkle updates with a sidebar update card | yes | **missing** (no signed updates yet) |
| Spell-checking toggle | yes | **have** (stock) |
| Getting Started guide; rerun onboarding | yes | **have** ("Welcome to Crescent" action) |

Crescent features Crest lacks in this area: Copy **Clean** URL, quote/text-fragment copy (Shared Quotes), Clear Today, folder hover previews (`site_preview.cc`), the Library Media grid and Spaces board, and an explicit no-AI provider set.

---

## 2. Gaps in detail

### G1. The command bar runs the whole command catalog and finds every kind of item

- **What Crest does:** about 60 commands (navigation, tabs, split, page tools, capture, export, devtools, translation, Reader, content blocking, utilities) are one catalog. Menus, shortcuts and the palette all read it. Each command has availability rules and a dynamic title ("Show Reader" or "Hide Reader"). The palette matches title, section or initials ("tsv"), and also finds Spaces, folders, archive items and settings pages. Commands that are unavailable on the current page don't appear.
- **How it's built:** `CrestMac/Features/Commands/Models/BrowserMacCommand.swift` (id, `isAvailable`, `title`, `run`), `CrestShared/Features/Chrome/Components/BrowserCommandPalette/BrowserCommandPaletteCommandRegistry.swift`, and `CrestCore/src/CrestCore/Domain/Palette/Finders/{CommandFinder,SpaceFinder,FolderFinder,ArchiveFinder,SettingsPageFinder}.cs`.
- **Crescent evidence:** `command_bar.cc` `Actions()` has 8 entries. `settings_shortcut_catalog.h` already lists about 60 `{command id, name}` pairs, but the bar doesn't use them.
- **Better design, and why:** one catalog means every bindable command can be found by typing, and the bar can never drift from Settings. Arc's bar does the same.
- **Porting sketch:** turn `settings_shortcut_catalog.h` into a `CommandCatalog` with `{id, name, section, aliases, icon, featured}`. In the bar, rank entries with the existing `CommandBarActionScore`, plus an initials matcher (first letters of words). Use `chrome::IsCommandEnabled(browser, id)` (BrowserCommandController) to hide disabled ones, and a small title-override hook for toggles (Reading mode, sidebar). Add row kinds `kSpace` (from `SpaceRecords`), `kFolder` (folder registry), `kArchive` (archive store search) and `kSettingsPage` (native settings sections). Keep the existing rule that partial action matches score below verbatim search.
- **Effort:** M. **Value:** high.

### G2. Learning, open-with modifiers, Shift-Delete and section headers

- **What Crest does:** remembers which row a person picks for a typed text, per Space and on-device only. It leads once picked twice, decays, and can be cleared. Cmd/Shift-Cmd/Shift/Option+Return open in a background tab, new tab, split or Quick Window, and the selected row says where it will open while the keys are held. Shift-Delete removes a history row or forgets a pick. Results are grouped under headers (or Blended), with a configurable order and count, and an optional "why" line ("Often visited").
- **How it's built:** `CrestCore/.../Domain/Palette/PaletteMemory.cs`, `PaletteLeadRule.cs`, `PaletteReason.cs`, `Contracts/Palette/PalettePreferences.cs`, `PaletteActivation.cs`; UI in `BrowserCommandPaletteResultGroupView.swift` and `BrowserCommandPaletteRowTrailing.swift`.
- **Crescent evidence:** `kShortcuts` is enabled, but the bar never calls `ShortcutsBackend` or the OmniboxLog, so Chromium's own learning gets nothing from it. `Navigate()` fixes the disposition. There's no delete handling. The list is flat.
- **Better design, and why:** the bar is Crescent's primary navigation, and without learning it never gets faster. Modifiers make it a full replacement for the omnibox (Arc supports Cmd-Enter and Shift-Enter).
- **Porting sketch:**
  - Learning: after a match row is accepted, build an `OmniboxLog` and send it through `OmniboxEventGlobalTracker::OnURLOpened`, or call `ShortcutsBackend::AddOrUpdateShortcut(text, match)` directly. That gets Chromium's shortcuts learning for free, per Profile and off in Incognito. Add a "Clear learned choices" button in Settings (`ShortcutsBackend::DeleteAllShortcuts`).
  - Modifiers: map `ui::DispositionFromEventFlags` to NEW_BACKGROUND_TAB / NEW_FOREGROUND_TAB, Shift to `OpenSplitPane`, and Option to a future Little Crescent. Show the hint text in the row's `hint` field while modifiers are down (watch `OnKeyEvent` for flag changes).
  - Shift-Delete: `AutocompleteController::DeleteMatch` for deletable matches.
  - Sections: group rows by `RowKind` with small header views. "Blended" is the current behaviour.
- **Effort:** S–M. **Value:** high.

### G3. Search providers: Tab-to-search chips, @ scopes and query options

- **What Crest does:** while you type the first word, chips show every provider whose shortcut matches. Tab (or `$yt` plus a space) enters that provider, shown as a coloured pill, and only that provider's suggestions appear. `@tabs/@history/@saved/@actions/@spaces` narrow the results. Each provider has options that add URL parameters, such as Google *Hide AI Overviews* (`udm=14`), DDG/Brave *Hide AI*, SafeSearch, region and exact words. You can add providers with several shortcuts and a colour. There's a separate default for private windows.
- **How it's built:** `CrestCore/.../Contracts/Search/{SearchProvider,SearchProviderOption,CustomSearchProvider,SearchCatalog}.cs`, `Contracts/Palette/{PaletteScope,SearchProviderSpaceTrigger}.cs`; UI in `BrowserCommandPaletteProviderChips.swift`, `BrowserSearchProviderPill.swift`, `BrowserSearchProviderGlow.swift`, `CrestShared/Features/SearchProvider/*`.
- **Crescent evidence:** the bar's Tab key only accepts inline completion. `IsPresentable` drops `kStarterPack`. There's no option layer over TemplateURL, and no private-window default.
- **Better design, and why:** keyword search is one of Chromium's best features, and the custom bar currently hides it. "Hide AI Overviews" fits Crescent's existing no-AI decision and costs very little.
- **Porting sketch:**
  - Chips and pill: on each keystroke, look up `TemplateURLService::AddMatchingKeywords(prefix)`. On Tab with a keyword match, enter "keyword state": show a pill view with the favicon and name, set `AutocompleteInput` with `set_keyword_mode_entry_method` and `prefer_keyword`, and let KeywordProvider/SearchProvider produce scoped matches. Escape or Backspace on empty text leaves it.
  - Scopes: allow the starter-pack `@tabs/@history/@bookmarks` and add Crescent `@spaces` and `@actions` as local filters.
  - Options: a per-engine pref dictionary `crescent.search.options[guid]` and a `SearchTermsData`-style rewrite. Add the `udm=14` parameter to the Google search URL when the user chooses it, applied in the bar's `Navigate()` and in a `TemplateURLService` observer for the omnibox.
  - Private default: a pref read when the Profile is off-the-record.
  - Keep AI/ask providers excluded; that's the owner's decision.
- **Effort:** M. **Value:** high.

### G4. Peek, Little Crescent (Quick Window) and Link Routing

- **What Crest does:**
  - Peek: a link opens in a dimmed overlay above its source tab, tied to that tab. Cmd-O promotes it and Cmd-W closes it. Dragging a link pulls out a live Peek, and you can choose which modifier-click opens Peek.
  - Quick Window: external links open in a small window with back/forward, Site Controls, extensions and the palette in place. "Open in" moves it to a Space. It has a global hotkey, auto-archives after 1–24 h, can remember the Space per site, and shows sign-in popups.
  - Link Routing: ordered Contains / Is Exactly URL rules that send links from other apps to a Space before the default.
- **How it's built:** `CrestMac/Features/TransientBrowsing/*`, `CrestMac/Features/QuickWindow/*`, `CrestMac/Infrastructure/WebKit/LinkDrag/*`, `CrestCore/.../Contracts/Links/LinkRoute*.cs`, `Application/Device/Queries/RouteExternalLink.cs`, `CrestShared/Features/Settings/BrowserPlatformLinkRouteEditor`, `CrestMac/Infrastructure/BrowserShortcuts/BrowserMacGlobalShortcut.swift`.
- **Crescent evidence:** the status doc says "Little Arc, Peek … remain unimplemented" and "routing … remain".
- **Better design, and why:** these are core Arc identity features. Crest's version adds a global hotkey and per-site memory.
- **Porting sketch:**
  - Peek: a child `views::Widget` holding a `WebContents` created with the source Profile, anchored over the contents view, with a scrim. Promote it by inserting that WebContents into the TabStripModel. Intercept with a `WebContentsDelegate::OpenURLFromTab` hook for the chosen modifier. Drag-to-Peek through a drop target on the contents view.
  - Little Crescent: a `Browser::TYPE_POPUP`-style window or a custom `TYPE_NORMAL` with a slim frame. External URL entry is through `app_controller_mac.mm` `application:openURLs:`.
  - Routing: a Profile/Local State list of `{pattern, match, profile, space}` evaluated in `StartupBrowserCreator` / `app_controller_mac` before default handling.
  - Global hotkey: reuse `ui::GlobalAcceleratorListener` (already used for extension global commands).
- **Effort:** L. **Value:** high. Coordinate with the sidebar/tabs scan.

### G5. The third shortcut tier: "Use Both" with a press-again notice

- **What Crest does:** a command such as Cmd-S or Cmd-F goes to the page first. If the page keeps the keys, a notice "Press ⌘S Again to Show Sidebar" appears after about 250 ms, and a second press within 2 s runs the browser command before the page sees it. Defaults differ per command (window/tab management is always Prefer Crest).
- **How it's built:** `CrestCore/.../Contracts/Shortcuts/ShortcutPreference.cs`; `CrestMac/App/Shell/BrowserMacPageKeptShortcut.swift` (tracks the press timestamp and first responder; the page "lets go" when the event returns unhandled to the menu bar); `BrowserNotice.pressAgain`.
- **Crescent evidence:** `settings_shortcuts.cc` stores only `browserPriority` (bool). Cmd-S toggles the sidebar, and many web apps use Cmd-S.
- **Better design, and why:** with only two tiers, the user must choose between losing the site's shortcut and losing the browser's. The third tier solves this without settings.
- **Porting sketch:** in `BrowserView::PreHandleKeyboardEvent` / `HandleKeyboardEvent` (and the macOS `chrome_command_dispatcher_delegate.mm` path Crescent already patches), store a tri-state preference. With UseBoth, don't pre-handle. In `HandleKeyboardEvent`, an unhandled event runs the command as now. If the renderer consumed it, start a 250 ms timer and show the toast. Remember `{command, accelerator, timestamp, focused WebContents}`. A second matching press within 2 s is pre-handled. Migrate the bool: true becomes PreferBrowser and false becomes PreferWebsite.
- **Effort:** S. **Value:** medium-high.

### G6. Capture Page (Arc-style capture tool)

- **What Crest does:** ⇧⌘2 dims the page. Drag a rectangle (12 px minimum, Esc cancels) and the region is copied to the clipboard with a "Capture Copied" notice. "Copy Full Page Capture" copies the whole page, and "Capture in Portrait Mode" saves a 720 px-wide full-page snapshot on a gradient card with a shadow, through a Save panel.
- **How it's built:** `CrestMac/Features/Browser/Components/BrowserDeveloperToolbar/BrowserDeveloperCaptureTools.swift` (overlay, geometry), `CrestMac/Infrastructure/Pages/BrowserPage.swift:642-720` and `912-990` (engine capture, compositing), `CrestShared/Infrastructure/Engines/Presentations/PageCaptured+EnginePage.swift`.
- **Crescent evidence:** the catalog maps "Capture…" to `IDC_SHARING_HUB_SCREENSHOT`. That's the upstream screenshot path, which is flagged and may be gone or inert in 157. Nothing in `chromium/crescent` owns it, and no QA evidence of the capture itself was found.
- **Better design, and why:** clipboard-first capture with no editor step is the fast Arc behaviour. The full-page and "pretty" capture are useful for sharing.
- **Porting sketch:**
  - Overlay: a transparent `views::View` over the contents container that draws the even-odd scrim and dashed rectangle and handles mouse drag and Esc.
  - Region capture: `content::RenderWidgetHostView::CopyFromSurface(rect, size)` mapped from DIP to pixels, then `ui::ScopedClipboardWriter::WriteImage`, then the Crescent toast.
  - Full page: the DevTools `Page.captureScreenshot` with `captureBeyondViewport` through `content::DevToolsAgentHost`, or the paint-preview capture `components/paint_preview`.
  - Portrait mode: composite with Skia (gradient, rounded clip, drop shadow) and use `SelectFileDialog` to save as PNG.
  - Keep ⇧⌘2.
- **Effort:** M. **Value:** medium-high.

### G7. Now Playing media card

- **What Crest does:** a sidebar card shows the active media session: artwork, title, play/pause, previous/next, mute and volume. Live spectrum bars are measured only while visible. Several sessions stack as a deck. Clicking the card shows the playing tab, and it can be hidden.
- **How it's built:** `CrestShared/Features/SidebarWidgets/Components/BrowserNowPlayingSidebarWidget.swift`, `BrowserSidebarWidgetDeck.swift`, `CrestShared/Application/MediaSessions/{BrowserMediaSessionStore,BrowserAudioSpectrumFeed,BrowserNowPlayingActionPerformer}.swift`.
- **Crescent evidence:** no media-session or audible code in `chromium/crescent`; only `audible` as an auto-archive guard (`settings_policy.h`). The stock Global Media Controls button lives in the toolbar, which Afterglow hides.
- **Better design, and why:** Arc's sidebar media player is a well-loved feature. Without a toolbar, Crescent has no media surface at all in Afterglow.
- **Porting sketch:** observe `MediaNotificationService` / `media_message_center::MediaNotificationItem`, which already aggregates sessions with artwork and actions, or `content::MediaSession` per tab. Build a views card at the sidebar bottom (above the footer) with buttons calling `MediaSession::Resume/Suspend/PreviousTrack/NextTrack` and `WebContents::SetAudioMuted`, and a click to activate the tab (across Spaces via `ActivateInItsSpace`). Skip the spectrum at first, or use `AudioStreamMonitor` levels for a simple meter.
- **Effort:** M. **Value:** medium-high.

### G8. One notice system, plus Reduce Motion / Transparency / Contrast

- **What Crest does:** every non-decision result is a top-of-window notice with an icon, at most one undo action, a duration that scales with message length, and a separate VoiceOver label. Notices go to the window being looked at. Each surface switches to opaque, stroked materials under Reduce Transparency or Increase Contrast and drops animations under Reduce Motion.
- **How it's built:** `CrestShared/Features/Notices/{BrowserNotice,BrowserNoticeCenter,BrowserNotices}.swift`, `Components/BrowserNoticeLayer.swift`; for example `CrestMac/Features/Browser/Components/BrowserLinkHoverPreview/BrowserLinkHoverPreview.swift` (`PreviewMaterial`).
- **Crescent evidence:** the toast controller is patched, but only the copy toast uses it. There's no zoom, download-finished or failure notice. No a11y preference checks were found in `chromium/crescent`, although themes use grain, glow and translucency.
- **Porting sketch:** extend the patched `ToastController`/`ToastView` with Crescent `ToastId`s (Zoom %, Downloaded *file*, Capture Copied, Press Again, Failure) and a length-based duration (about 60 ms per character, clamped). Anchor to the contents top when the toolbar is hidden. Read `gfx::Animation::PrefersReducedMotion()`, `ui::NativeTheme::UserHasContrastPreference()` / `InForcedColorsMode()` and macOS `accessibilityDisplayShouldReduceTransparency` in `ThemeTokens` to drop grain/glow and use opaque, stroked panels.
- **Effort:** S. **Value:** medium.

### G9. Developer toolbar for localhost

- **What Crest does:** on localhost, private IPs, single-label hosts, `.local`/`.test` and file URLs, a slim toolbar appears automatically (it can be turned off; Shift-Cmd-I shows it anywhere). It has an editable full URL, copy link, site settings, viewport presets and custom size rendered inside the window, capture tools, and toggles for Console, Network and Elements.
- **How it's built:** `CrestShared/Infrastructure/PageActions/Developer/{URL+LocalDevelopment,DeveloperPanel}.swift`, `CrestMac/Features/Browser/Components/BrowserDeveloperToolbar/*`.
- **Crescent evidence:** "Developer Mode remain[s] unimplemented". Arc has Developer Mode too.
- **Porting sketch:** detect local URLs with `net::IsLocalhost`, `net::IPAddress::IsPubliclyRoutable()` (false means private) and a suffix list, observed in `WebContentsObserver::PrimaryPageChanged`. Add a views strip above the contents. Do viewport emulation with `Emulation.setDeviceMetricsOverride` through an internal DevToolsAgentHost client, or `blink::DeviceEmulationParams` via `WebContents::GetRenderWidgetHostView`. Panel buttons call `DevToolsWindow::OpenDevToolsWindow(contents, DevToolsToggleAction::ShowConsolePanel()/Inspect())`.
- **Effort:** M. **Value:** medium (developer audience).

### G10. History in the Library, Paste and Go, calculator

- **What Crest does:** History is a utility list beside Archive and Downloads, with Today, This Week and older sections, recency filters, search, Clear History in the filter menu, and Cmd-F searching the open list. The palette offers Paste and Go and a local calculator.
- **How it's built:** `CrestShared/Features/Utilities/Models/{BrowserUtilitySurface,BrowserUtilityListFilter,BrowserUtilityTimeSection}.swift`, `CrestCore/.../Domain/Palette/{Calculation.cs,Finders/PasteFinder.cs}`.
- **Crescent evidence:** the Library rail has Media, Downloads, Easels (disabled), Spaces, Boosts (disabled) and Archived Tabs, but no History. The bar drops `kClipboardUrl`.
- **Porting sketch:**
  - History: a `HistoryView` in `library_views.cc` using `history::HistoryService::QueryHistory` with `QueryOptions` (text, begin/end), grouped by day like the archive panel, with row menus (open, open in split, remove via `DeleteURLs`).
  - Paste and Go: when the bar opens with no edit, read the clipboard via `ui::Clipboard::ReadText`. Gate it to avoid macOS paste-privacy prompts: check `NSPasteboard detectPatternsForPatterns:` (probableWebURL) first, and only read if a URL is detected. Show one row.
  - Calculator: a small shunting-yard parser over `+ − × ÷ ^ ( ) %`, no identifiers. Its row leads, and Return copies the answer.
- **Effort:** M (History), S (each of the others). **Value:** medium.

### G11. On-device page translation (owner decision)

- **What Crest does:** whole-page translation for Chromium pages using Apple's on-device Translation framework. JavaScript collects text nodes, Swift translates them in batches, the DOM is rewritten, and a restore token allows Show Original. It detects language once the page settles, can auto-translate into downloaded languages, translates selected text from the context menu, and opens a toolbar with Shift-Cmd-L.
- **How it's built:** `CrestShared/Infrastructure/PageActions/Translation/{BrowserPageTranslation,BrowserTranslationJavaScript,BrowserTranslationDocument,BrowserTranslationLanguageCatalog}.swift`, `CrestShared/Features/PageTranslation/{BrowserTranslationHost,BrowserTranslationControls}.swift`.
- **Crescent evidence:** stock Chromium Translate (Google servers for the translation) plus a reset-prompts control.
- **Better design, and why:** page text never leaves the device. Crescent avoids Google services and AI elsewhere, but Translate still sends page text to Google.
- **Porting sketch:** keep Chromium's translate UI and `TranslateManager` language detection (CLD3, local). Replace the translate script/server with an on-device backend: a small Swift helper (XPC or dylib) wrapping `TranslationSession` on macOS 15+, which Chromium can call over Mojo from the browser process. Inject a text-node collector and rewriter through an isolated world (`ExecuteJavaScriptInIsolatedWorld`). The other route is Chromium's own on-device translation service (`components/services/on_device_translation`), but that downloads a Google binary component. Both use ML models, so the owner must sign off under the no-AI policy.
- **Effort:** L. **Value:** medium.

### G12. Smaller items

- **Download feedback.** Crest draws a quadratic-curve "flight" from the click point to the downloads button, and drag-out works from finished rows (`CrestMac/Features/Downloads/Feedback/Models/BrowserMacDownloadFlightPath.swift`, `View+BrowserDownloadFileDrag.swift`). For Crescent, animate a layer from the page to the archive-box button, and implement `WriteDragDataForView` with `DragDownloadItem` (as the stock bubble does). S, low-medium.
- **Dock tile plug-in.** It shows the chosen icon even while the app isn't running (`CrestDockTilePlugin/CrestDockTilePlugin.swift`). For Crescent, add an `NSDockTilePlugIn` bundle in `Contents/PlugIns` that reads the icon choice from shared defaults and draws the Prism mesh PNG chosen at runtime. It needs packaging plus a distributed notification on change. S, low.
- **Start page.** The palette is embedded in a branded start surface (`CrestShared/Features/StartPage/*`). Crescent's open issue is "the stock New Tab Page after onboarding". Replace chrome://newtab with a minimal Crescent WebUI or native view that opens the bar. S–M, medium.
- **Address field.** Crest shows loading progress in the address field and has a Copy URL button. Crescent's sidebar URL field shows no progress. Use `WebContents::GetLoadProgress()` and `LoadProgressChanged` to paint a hairline. S, low.

### G13. Coding-agent MCP server (owner decision)

- **What Crest does:** off by default. A helper binary (`Contents/Helpers/crest-browser mcp`) speaks MCP over stdio to the app through a per-bundle Unix socket. Agents are approved by their verified code signature. Access is limited to chosen Spaces, never private windows or internal pages, password values and cookies are redacted, and script evaluation needs a separate opt-in. Every tab an agent touches shows its colour badge, an outline, a visible agent pointer and a Stop bar, and there's Stop All Agents. History deletion asks first.
- **How it's built:** `CrestAgents/{AgentToolDefinition+Browser,AgentSocketLocation,MCPProtocolVersion}.swift`, `CrestAgentHelper/*`, `CrestMac/App/Agents/*`, `CrestMac/Infrastructure/Agents/{BrowserAgentListener,BrowserAgentPeer,BrowserAgentAsking}.swift`.
- **Crescent evidence:** none; only CDP through command-line flags, which has no consent, scoping or visibility.
- **Porting sketch:** a helper that bridges stdio MCP to a browser-side `mojo`/Unix-socket endpoint. On the browser side, map tools onto an internal `content::DevToolsAgentHost` client per allowed tab (accessibility snapshot, Input dispatch, screenshot). Add consent dialogs (code-signature check via `SecCodeCopySigningInformation`), a per-tab badge and overlay view, and a Settings pane. It's a policy question for the owner: it doesn't add built-in AI, but it does enable external agents.
- **Effort:** L. **Value:** medium.

### G14. Sync (noted; out of this scan's depth)

Crest syncs Spaces, tabs, folders, splits, appearance, history and archive with iCloud, and has an explicit "Pull from iCloud" recovery. Crescent has only the Hub SQLite storage component. This is the largest functional gap overall. It's L effort and belongs to the continuity work.

---

## 3. Where Crest is not meaningfully better (keep stock Chromium)

Find in page (Chromium already shows counts and Crest has no case or whole-word options), zoom controls, print/PDF/MHTML, Open File, net-error pages, link hover status, auto-PiP and back-to-tab, macOS Now Playing and media keys, web notifications, tab audio and share indicators, download pause/resume (Crescent's Library already has it), and Reading mode (Crest's Reader is WebKit-only). Crescent is ahead on copying links (clean URL, Markdown escaping, quote links).

---

## 4. Ranked top-10 port list

| # | Port | Effort | Value | Why first |
|---|---|---|---|---|
| 1 | **Command bar = whole command catalog** plus Space/folder/archive/settings rows (G1) | M | high | Reuses the existing `settings_shortcut_catalog.h`; makes every feature discoverable |
| 2 | **Feed learning, open-with modifiers, Shift-Delete, section headers** (G2) | S–M | high | Small code; the bar is the main navigation surface |
| 3 | **Tab-to-search chips, @ scopes, provider options incl. Hide AI Overviews, private default** (G3) | M | high | Gets back Chromium keyword search; the no-AI option fits the product |
| 4 | **Peek + Little Crescent + Link Routing + global hotkey** (G4) | L | high | Core Arc features still marked unimplemented |
| 5 | **"Use Both" shortcut tier with press-again toast** (G5) | S | med-high | Fixes the Cmd-S/Cmd-F conflict with web apps cheaply |
| 6 | **Capture Page overlay: region/full/portrait to clipboard** (G6) | M | med-high | ⇧⌘2 is mapped but not owned or verified |
| 7 | **Now Playing sidebar card** (G7) | M | med-high | No media surface exists when the toolbar is hidden |
| 8 | **Unified toasts (zoom %, download done, failures) + Reduce Motion/Transparency/Contrast** (G8) | S | medium | Toolbar-less themes lose zoom feedback; accessibility gap |
| 9 | **Localhost developer toolbar with viewport presets** (G9) | M | medium | Arc Developer Mode parity; developer audience |
| 10 | **History in Library + Paste and Go + calculator** (G10) | M | medium | Completes the Library; small palette extras |

Next after the top 10: on-device translation (G11, owner decision), start page that replaces the stock NTP, download flight and drag-out, Dock tile plug-in, MCP agents (G13, owner decision), and sync (G14, continuity track).
