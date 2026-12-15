# Live checks for the desktop fixes of the Astra full review (2026-12-02)

What was run: two packaged `.dev` copies (`tools/package-macos-dev.py --output <app>`, no `--qa`; bundle id `com.crescentbrowser.macos.dev`), one of the baseline (main 1b96e33) and one of the fixed build, each on its own scratch `--user-data-dir` with two synthetic Spaces (Work and Home), `--use-mock-keychain`, `--force-renderer-accessibility`, `--disable-features=MacAppCodeSignClone,RemoteCoreAnimationAPI`, the offline host rule with the real sentinel (`tools/chromium-test-process.mjs` `onlyLocalHosts`), `download.default_directory` in scratch before the first launch (no download, Save or Export panel was used) and a private test pasteboard (`tools/mac-test-pasteboard.m`) whose log line must exist before anything is driven (the run is killed otherwise; it was, once, when the variable was not passed). Pages came from a loopback fixture server (titles one, two, three, aaa, bbb, solo, budget, Page A to C). The browser was driven through its own accessibility tree by a scratch in-process driver (not in the repository) and through the debugger port (`Target.createTarget`); nothing of the owner's browser, Profiles, folders or clipboard was touched. The Settings page in a few captures shows the scratch download folder.

Each item was run on the baseline first, then on the fixed build, with the same steps.

| Item | Steps | Baseline | Fixed | Screens |
| --- | --- | --- | --- | --- |
| R1.1 named internal-page pin | pin `chrome://settings/downloads`, name it "Downloads folder", Space options > Delete Space | Archive: "No matching archived tabs." | Archive row "Downloads folder · settings/downloads"; pressing it opens a tab with that name | `r1-1-*` |
| R1.2 imported split in an unopened folder | Home holds a collapsed imported folder "Reading" with a stacked 25/75 pinned split (Page A, Page B) and Page C, never opened; Folder options > Delete Folder… | three separate rows (Page A, Page B, Page C) | a split row "Page A \| Page B (2 tabs)", a row for each page and Page C; pressing the split row brings back a stacked pair with its first pane about a quarter high | `r1-2-*` |
| R1.4 pins of a closed window | pin `chrome://settings/downloads` ("Downloads folder") and a web page ("Budget"), tear a Today tab into a second window, close the first, Delete Space from the second | only the open Today tab is listed; both pins are gone | "Budget", "Downloads folder" and the open tab are listed | `r1-4-*` |
| R1.5 sign-in in an address | open `http://user:secret@host/…`: pin it, close it; archive another such tab | the pin keeps a saved address (it stays as an unloaded pin; "Replace Pinned URL" enabled); the Archive row reads `user:secret@127.0.0.1:…` | the pin has no saved address (Close closes it; "Replace Pinned URL" disabled); the row reads `127.0.0.1:…` | `r1-5-*` |
| R1.6 rejoin | split of two, Convert to Vertical Split View, divider dragged (first pane 194 high, second 493), Archive Item, "Restore" on the first page, File > Reopen Closed Tab | two separate tabs (no split view) | one split view again, "Top view"/"Bottom view", the same frames (194 and 493 high) | `r1-6-*` |
| R1.7 split that fills a saved tab group | split of two > Add Tabs to Group > New Group, Archive Item, the Archive | one row "aaa (2 tabs)" | that row and a row for each page; pressing a page row reopens the saved group (both pages as plain tabs, no split view) | `r1-7-*`, `r1-9-7-baseline-archive-rows.png` |
| R1.9 menu wording | tab menu of a Today tab in a group of two | "Close" | "Archive Tab"; choosing it lists the tab in the Archive | `r1-9-*` |

Not run live: Review 2 items 1, 2 and 5 (they need two windows and a race of 200 ms, a download with no target path, and a warning that expires after five minutes; they are covered by `download_choices_smoke`), R1.3 (the importer limit is checked by `browser_import_smoke --crescent-export` and the Archive record rules; the Delete Folder glue that keeps an unarchived import record was compiled but not driven), R1.8 (a `chrome-untrusted://` page cannot be opened from the address bar; `page_bar_policy_smoke` covers it).

## Second round (the Astra pass on 577e496)

Same method and the same two packaged copies as above (the fixed copy was packaged again after the last build of this round). The same safeguards: scratch Profiles, loopback pages, the offline host rule, the test pasteboard logged before anything was driven. `<port>` stands for the loopback server's port.

| Item | Steps | Baseline | Fixed | Evidence |
| --- | --- | --- | --- | --- |
| A1 Share Space and a sign-in in an address | Work holds a pin and a Today tab opened at `http://user:secret@127.0.0.1:<port>/…` (`cred-pin`, `cred-today`); Space options: Work > Share Space… > Copy Links; what the test pasteboard received | `## Work`, `- [cred-pin](http://user:secret@127.0.0.1:<port>/cred-pin)`, `### Today`, `- [cred-today](http://user:secret@127.0.0.1:<port>/cred-today)` | the same Markdown with `http://127.0.0.1:<port>/cred-pin` and `http://127.0.0.1:<port>/cred-today`; no `user` or `secret` anywhere on the pasteboard | pasteboard log lines, quoted here |
| A2 (i) a pin an earlier build saved with a sign-in | the baseline build saves a pin at `http://user:secret@127.0.0.1:<port>/cred-legacy`, the page moves to `/elsewhere`, the browser quits; the fixed build opens the same Profile | n/a (it wrote the address) | the row reads "elsewhere - Away from saved URL - Pinned", "Reset to Saved URL" is enabled, and choosing it opens `http://127.0.0.1:<port>/cred-legacy` (no sign-in) | quoted from the driver's output; no screen |
| A3 Delete Space and an older build's long address | Home holds a collapsed imported folder with Page C and a node whose address is 9,001 bytes ("Long page", as an older build kept it); Delete Space: Home; the Archive; the stored import records 13 s later | the Archive lists only Page C; the long node is `removed: true` (lost from the Archive and from the import) | the Archive lists Page C; the long node is `removed: false` and the import's issues hold `{"reason":"oversized-field-not-imported","source_key":"k6"}` | `a3-baseline-archive.png`, `a3-fixed-archive.png`, the driver's `readprefs` |

Run by the policy smokes, the compiled probes and the mutation checks instead (not live): A2 (ii) a phone's pin address (the production function `InboundPinAddress` in `pin_state_smoke`, and the build; the phone path itself needs the fake phone and was not driven), A4 (a split view of three closed in every order, `archive_record_smoke` with the real restore service, 18 cases; and `tools/chromium-split-close-smoke.mjs` on the packaged copy), A5 (`AWarningBelowTheFoldStartsNoClock`; the scrolling glue was compiled, not driven), A6 (`ADownloadWithoutATargetIsNeverSetToOpen`), A7 (the Delete Folder count was compiled, not driven; the offline-rules test fails with the catch-all removed).

## Third round (the narrow pass on 6e2827b)

Same method and the same two packaged copies (the fixed copy was packaged again after the last build of this round). `<port>` is the loopback server's port.

| Item | Steps | Baseline | Fixed |
| --- | --- | --- | --- |
| Tab menu > Copy 2 Links | Today tabs `http://user:secret@127.0.0.1:<port>/cred-a` and `http://127.0.0.1:<port>/plain-b`; click the second row, shift-click the first; the first row's menu offers "Copy 2 Links"; choose it; what the test pasteboard received | `http://user:secret@127.0.0.1:<port>/cred-a` and `http://127.0.0.1:<port>/plain-b`, one per line | `http://127.0.0.1:<port>/cred-a` and `http://127.0.0.1:<port>/plain-b`; no `user` or `secret` on the pasteboard |

Run by the policy smokes and mutations instead (not live): an invalid address in the selection is skipped (`TAB_LINKS_PASS`, with the function changed back to `spec()` it fails); the command bar's text for an invalid address, the Imported Pages tooltip and the phone collector's kept pins are compiled, not driven (the first two need an address the browser will not open, the last needs the fake phone). The split-close smoke on the packaged copy of this build: 60 of 60.

## Fourth round (the narrow pass on 08064c1)

Same method and packaged copies (the fixed one packaged again after the last build of this round); the library was written into the scratch Profile's Preferences before the first launch.

| Item | Steps | Baseline | Fixed | Screens |
| --- | --- | --- | --- | --- |
| Export into Folder with unopened imported pages | Work holds an imported Today page "News today" (https) and an inert page "Local file" (`file:`), never opened; Home holds nothing; Space options: Work > Export "Work" into Folder > Home; the stored import records 12 s later | both records `removed: true` (Space 1); the sidebar of Home lists no imported pages; the Archive is empty | both records `removed: false`, now in Space 2 (Home); Home's sidebar lists "Imported pages: News today · Today" and "Local file" (disabled, inert) under the folder "Work" | `r4-export-baseline-home-no-imported-pages.png`, `r4-export-fixed-home-imported-pages.png` |

Run by the policy smokes and mutations instead (not live): the Quick Window's drag, copy and QR code (a drag into another application cannot be recorded by the test pasteboard; the helper is `URL_DISPLAY_PASS` and the four hunks compile), the Delete Profile count, the unnamed imported page's label (the importer's fixture run), and the `blob:` and nested `view-source:` rules.

## Fifth round (the pass on 9284784)

Same method and packaged copies (the fixed one packaged again after the last build of this round). The "baseline" copy is main 1b96e33, as in the earlier rounds, not the previous head. `<port>` is the loopback server's port.

| Item | Steps | Baseline | Fixed | Screens |
| --- | --- | --- | --- | --- |
| More > Cast, save, and share > Copy link | a tab at `http://user:secret@127.0.0.1:<port>/cred-page`; Page Controls > More > Cast, save, and share > Copy link; the test pasteboard | `http://user:secret@127.0.0.1:<port>/cred-page` | `http://127.0.0.1:<port>/cred-page` | pasteboard line, quoted |
| the same menu > Create QR code | the dialog's "URL" text field | `http://user:secret@127.0.0.1:<port>/cred-page` | `http://127.0.0.1:<port>/cred-page` | the accessibility tree's value, quoted. "Send to your device" is in the menu and disabled |
| Export Space into Folder: Archive, folders, split | Work: folder Projects (open, one pin), collapsed folder Later (a pending pin and a pending 30/70 pinned split), an imported Archive record, one closed Today tab (both listed in Archived Tabs before); Export Work into Home | Archived Tabs: "No matching archived tabs."; Home/Work holds Plan, Memo, Left and Right flat beside empty folders Projects and Later; the pair is two independent pins; the record keeps Work's id | both Archive rows listed (the record's Space is Home's); Home/Work/Projects holds Plan; Home/Work/Later holds Memo and "Split view: Left \| Right", whose panes open 294 and 700 wide | `r5-export-baseline-archive.png`, `r5-export-baseline-sidebar.png`, `r5-export-fixed-archive.png`, `r5-export-fixed-sidebar.png`, `r5-export-fixed-later-expanded.png`, `r5-export-fixed-split-open.png` |

Run by the policy smokes and mutations instead (not live): Copy link to highlight (it needs a selection in a page and the page's context menu; `LINK_TO_HIGHLIGHT_PASS` composes Chromium's own `AppendSelectors` on the cleaned address), a valid address with no sign-in (`blob:null`), the omnibox's edited-text rule, and the failing exports of the import helper.

## Sixth round (the pass on fafa891)

Same method and packaged copies (the fixed one packaged after the last build of this round; baseline is main 1b96e33). The test pasteboard logs every `setString:forType:` with its type, `org.chromium.source-url` included, so both representations of one copy can be read side by side. `<port>` is the loopback server's port.

| Item | Steps | Baseline | Fixed |
| --- | --- | --- | --- |
| Ordinary copy of a selection from a signed-in page | a tab at `http://user:secret@127.0.0.1:<port>/cred-copy`; Edit > Select All, Edit > Copy | `public.utf8-plain-text` the page text; `org.chromium.source-url` `http://user:secret@127.0.0.1:<port>/cred-copy` | the same text; `org.chromium.source-url` `http://127.0.0.1:<port>/cred-copy` |
| Copy Link to Highlight (page context menu, with the selection) | right-click the selected text; Copy Link to Highlight | `public.utf8-plain-text` `http://user:secret@127.0.0.1:<port>/cred-copy#:~:text=cred%2Dcopy,Synthetic%20fixture%20page.` (main has not the round-5 fix); `org.chromium.source-url` `http://user:secret@127.0.0.1:<port>/cred-copy` | `public.utf8-plain-text` `http://127.0.0.1:<port>/cred-copy#:~:text=cred%2Dcopy,Synthetic%20fixture%20page.`; `org.chromium.source-url` `http://127.0.0.1:<port>/cred-copy` |

The round-5 fix of the visible link text was therefore not enough on its own: the second representation is cleaned at the one writer (`ClipboardMac`), which also covers the first row and every other copy from a page. This also closes the "not driven live" note on Copy link to highlight in the fifth round.
