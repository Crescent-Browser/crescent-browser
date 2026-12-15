# Import edge cases across browsers

One scripted user (`scenario.mjs`) is put into several browsers, each
browser stores it in its own format, and Crescent imports every result. All
of them came from the same input, so any difference between what went in and
what Crescent imported, or between browsers, is a discrepancy to explain or
fix.

The scenario covers what real Profiles contain and where importers tend to
break:

- **Profiles:** three, with names in emoji, CJK and accents. One is empty.
- **Bookmarks:**
  - folders nested 12 deep, empty folders, emoji, Arabic and Japanese names;
  - duplicate pages and duplicate folder names, and a folder named like a root;
  - names with leading spaces, zero-width characters or no name at all;
  - `javascript:`, `chrome://`, `file:`, `data:`, `mailto:`, `view-source:`
    and `ftp:` links, a link with a user name and password, and an
    internationalized domain;
  - a 1,000-character title, a 6,000-character URL, a 5,000-character title
    and folder name, and a 70 KB `data:` URL.
- **Windows:**
  - pinned tabs, and named, unnamed and collapsed tab groups;
  - a tab with back and forward history, internal and `data:` pages, an
    unloaded tab, and a second window;
  - Incognito and popup windows, and a closed tab, none of which may come
    across.

## Files

| File | What it does |
| --- | --- |
| `scenario.mjs` | The user, as data. Pages are on a fixed loopback port, so URLs match in every browser. |
| `pages.mjs` | Serves those pages: their titles and a favicon each. |
| `driver/` | An extension that replays one Profile through the browser's own APIs (`bookmarks`, `tabs`, `tabGroups`). |
| `run.mjs` | Launches a Chromium-family browser once per Profile with the driver, then quits it so it saves its session. |
| `synthetic.mjs` | Writes the scenario's bookmarks as Chrome-format files without running a browser. |
| `compare.mjs` | Imports a data folder with `browser_import_smoke` (the app's reader, decoder and parser) and diffs it against the scenario. `show.py` prints the diff. |

## Running

```sh
node tools/import-edge-cases/pages.mjs &        # keep it running
node tools/import-edge-cases/run.mjs "<Browser.app>" <new data folder> - <report.json>
node tools/import-edge-cases/compare.mjs .cache/chromium/src/out/Crescent/browser_import_smoke \
  "<source name, e.g. Brave>" <data folder> --no-mobile | python3 tools/import-edge-cases/show.py
```

Edge turns a command-line extension off in every new Profile; run it with
`DRIVER_VIA_DEVTOOLS=1`, which loads the driver over DevTools instead.
`compare.mjs` reads with `--use-mock-keychain`, so a browser's encrypted
copies (as Chromium 160 writes them) are read the way they were written.

To test another browser's own "Import from Chrome", copy a replayed
Chromium-format data folder to `<fake home>/Library/Application
Support/Google/Chrome`. Then start that browser with `CFFIXED_USER_HOME=<fake
home>`, a new `--user-data-dir` and `--use-mock-keychain`, import through its
UI, quit it, and compare its folder. Leave passwords, cookies and extensions
unticked.

`tools/test-browser-import.py` runs the synthetic part on every import check.

## Isolation

- Every run uses a new, throwaway data folder (`--user-data-dir`) and the mock
  keychain (`--use-mock-keychain`). It never reads or writes a person's real
  browser data or Keychain.
- To test another browser's own "Import from Chrome", give `run.mjs` a fake
  home folder as its third argument. `CFFIXED_USER_HOME` then points the
  browser at a Chrome folder inside it, and the real one is never seen.
- Only run browsers the owner has approved. Unpack them into a scratch folder;
  don't install them, and don't run their installers or updaters. Never open
  them by double-clicking: that uses their normal data folder, which is the
  person's own if they use that browser.

## Known limits

- Extensions can't create bookmarks in an empty Mobile bookmarks root, so
  scripted runs pass `--no-mobile`. The synthetic files cover that root.
- An extension that isn't allowed in Incognito can't see the Incognito window
  it opens. That doesn't matter here: Chromium never saves Incognito to the
  session.
- The driver's `tabs.goBack` step can report "Cannot find a next page in
  history" even though the tab has back history (navigating over CDP keeps
  it). The import then shows the page the tab was really on, and the history
  tab reads as a difference in the comparison. That difference comes from the
  driver, not the importer.
- Some differences come from the browser, not the importer:
  - Opera's bookmarks API merges duplicates.
  - Vivaldi doesn't load tabs an extension opens in the background, so those
    tabs have nothing to restore. Vivaldi also adds new tabs next to the
    active one, so its tab order differs.
  - Edge and Opera rewrite some internal pages.
  - Vivaldi and Opera ship Speed Dial bookmarks; the comparison counts them
    (`vendorBookmarks`) instead of listing them.
