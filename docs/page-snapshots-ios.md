# Snapshots on the iPhone (brief for the iOS session, 2026-11-26)

Status: plan for the owner's approval, revised with the owner's answers of 2026-11-26. The feature, the format, the storage and the protocol are in `docs/page-snapshots.md` (the desktop plan, its own PR); read it first. This brief is the phone's half. The desktop session builds:
- the shared writer, with its C header;
- the shared extractor script;
- the protocol and the Hub's file store, including the core calls in `native/core/sync`.

The iOS session builds what is under `ios/`.

## 1. What the person sees

- **A Snapshot tile.**
  - Where: in the page sheet that the chevron button at the bottom right opens (`BottomBarView.swift` `pageMenuButton` → `BrowserViewController.presentPageActions()` → `PageActionsView`), right after **Pin**. The tile row is `Find on Page · Reader Mode · Pin · Snapshot · Share`.
  - Code: a fifth `tile(...)` in `ios/CrescentMobile/UI/PageActionsView.swift` (the `HStack` with `pagePin`), with:
    - symbol `camera.viewfinder`, label "Snapshot", id `pageSnapshot`;
    - `case snapshot` in `Action`, and `case .snapshot` in `BrowserViewController.perform(_:)` beside `.pin`.
  - Five tiles must fit at the smallest supported width: smaller labels, or the row scrolls. The UI test checks both sizes.
- **Tapping Snapshot opens "Snapshot to"**, a small popup above the page sheet. It is built like the **Pin to** popup (`ios/CrescentMobile/UI/PinPopoverView.swift`, from #130), and should share its code where it can.
  - **Title:** "Snapshot to".
  - **The list:** the Spaces, each with its icon or emoji and name, the current one marked, and the Profile's name when the phone has more than one. Many Spaces scroll, as in Pin to.
  - **Tapping a Space saves the snapshot there at once.** A tap outside cancels.
  - **Below the list, always in view: Save as**, a two-part control:
    - **Full Page** (the default): everything on the page, with video, charts and widgets as pictures;
    - **Reader**: just the article, its text and pictures, laid out for reading, like Reader Mode (and Arc's Reader on iOS).

    One line under the control says what the chosen option keeps: "Everything on the page; video and widgets become pictures." or "Just the article's text and pictures."
  - **When the page has no article** (the Reader check finds none, as `ReaderArticle` does today), Reader is disabled, with the line "No article found on this page." The person's last choice is remembered for next time.
  - Accessibility ids: `snapshotPopover`, `snapshotSpaces`, `snapshotSaveAs`.
- **Disabled tile.** When the page can't make a small file, the tile is disabled. Tapping it shows the reason in one line. The reasons are the same as the desktop's (desktop plan, section 2), for example "This is an app, not a page, so it can't be saved." or "Wait for the page to finish loading."
- **After a snapshot.** A toast, "Snapshot saved to <Space>". The snapshot tab appears at once, even before the Mac has it.
  - **It is an ordinary tab** with a snapshot icon in front of its title, so it's never mistaken for a live page.
  - **Where it lands.** In the Space chosen in Snapshot to: right after the tab it was taken from when that tab is pinned in that Space, otherwise at the end of that Space's pinned items.
  - **Moving it.** The person can move it anywhere a tab can go in the sidebar, and it follows that place's rules.
- **Opening a snapshot tab** shows the saved copy, with a native bar: "Snapshot · <site> · <date>" and **Open Live Page**. The snapshot tab's long-press menu has **Open Live Page in New Tab** too. Both open the original address in a new tab.
  - A snapshot from the Mac that this phone hasn't downloaded yet is fetched.
  - When it can't be loaded, the tab shows why and what to do (section 4).
- **Private tabs** never offer the tile. Signed-in pages are saved without asking: a snapshot is a static file, so viewing it never needs signing in.

## 2. Taking a snapshot on the phone

1. **Pre-check.** Uses what the phone knows without touching the page:
   - the scheme (http or https only);
   - the type from `WKNavigationResponse` (video, audio, downloads and feeds are refused; PDFs and images go to steps 4 and 5);
   - whether the page is still loading;
   - private tabs.
2. **Extract.** The mode chosen in Save as (Full Page or Reader) goes to the extractor.
   - Run the shared `extract.js` in a dedicated `WKContentWorld` (as `ReaderArticle.swift` uses one), via `callAsyncJavaScript`. It returns the JSON block list, images, screenshot areas and the capture check's verdict.
   - Bundle the script from `native/core/snapshot/extract.js` at build time (one copy, not a fork).
3. **Do the platform work.**
   - **Screenshots.** `WKWebView.takeSnapshot(with:)` with the area's rect. Scroll each area into view first and wait a frame, since only what is rendered is captured. The script hides sticky and fixed elements during the capture.
   - **Image bytes.** In this order:
     1. read the loaded image in the content world (same origin, or CORS-enabled images);
     2. else fetch it with an ephemeral `URLSession` with no cookies;
     3. else take a screenshot of its area.

     Never fetch with the person's cookies.
   - **Encoding.** The phone scales each image to at most 1000 px wide, then hands raw RGBA to the shared core, which encodes WebP with libwebp: lossy for photos, lossless for screenshots of text and UI (desktop plan, section 9, decision 5).
     - iOS's ImageIO has no WebP writer, so `CrescentCore` adds libwebp as a vendored C target, pinned to the same revision Chromium ships, with its BSD notice in Acknowledgements.
4. **PDFs.**
   - Get the PDF's bytes from `createWebArchiveData()` (the main resource), or otherwise an ephemeral fetch with no cookies.
   - Read them with PDFKit: the text of the first 50 pages, a page 1 cover image 600 px wide, and page images where figures need them.
   - Limits and refusals as in the desktop plan, section 2.
5. **Write.** Call the shared writer through `CrescentCore`, which adds `native/core/snapshot` to its sources and the C header `crescent_snapshot.h`. It takes the JSON plus the encoded images, and returns Crescent Snapshot HTML. Swift never writes snapshot HTML itself.
6. **Keep and upload.**
   - Seal the file with the core's blob sealing (`blobKey` from the vault key; the desktop plan, section 6), and save it in the app container.
   - Show the snapshot tab at once from the local file.
   - Put `{node id, hash, bytes, capturedAt}` in an outbox, like the Share extension's (`Model/Outbox.swift`).
   - When the Mac is reachable, `PUT /v2/blob/<hash>` through `HubClient` (new `putBlob`/`getBlob` calls the core adds). Only after the upload succeeds, publish the pin with its `capture` group.
   - Keep the local file afterwards as the cache. Retries use the same hash, so they can't duplicate anything. Back off as `SyncEngine` does.

## 3. Reading snapshots (ships first)

The desktop publishes nothing until phones read version 3 (desktop plan, section 6), so this step comes first.

- **Sync.** Accept `minReaderVersion` 3 and the `capture` group in the sync bridge and its saved checkpoint. A pin or tab with a capture is a snapshot tab: snapshot icon, title, and placement as for any tab.
- **Fetching.**
  - On open: `GET /v2/blob/<hash>`, check the hash, open it with the file key from its reference, show it, and keep it (section 4).
  - Every case where it can't be loaded is in section 4.
- **The viewer.**
  - A `WKWebView` with:
    - a non-persistent `WKWebsiteDataStore`;
    - `WKWebpagePreferences.allowsContentJavaScript = false`;
    - a `WKContentRuleList` blocking `^https?://` (not everything: the images are `data:`);
    - `loadHTMLString(html, baseURL: nil)`.
  - In `decidePolicyFor`:
    - a link opens the live page in a new tab;
    - a `#` link stays in the copy;
    - nothing else navigates.
  - The snapshot bar is native, above the web view, not part of the HTML.
- **Deleting.** Deleting a snapshot tab works like deleting a pin, and removes the phone's copy. "Delete all snapshots" works as section 4 says.

## 4. When a snapshot can't be loaded

Snapshots live on the Mac, and the Mac's Hub is only reachable on the same network while Crescent is open there. So "not reachable" is normal, and the phone has to say clearly why and what to do. It must never show a blank page or a spinner that doesn't end.

**One view for every case.** A snapshot tab that can't show its copy shows, in place of the page:
- an icon, a short title and one line saying why;
- one main action (Retry, Open Settings, Update, Pair Again);
- **Open Live Page**, always offered;
- "Last connected to your Mac <time ago>", when known.

It reloads by itself the moment the reason goes away (the Mac becomes reachable, the network comes back), so the person never has to tap Retry after fixing things.

**What the phone can tell apart.** It knows:
- its network: none, Wi-Fi or cellular only (`NWPathMonitor`, already in `HubDiscovery`);
- whether Local Network access was refused (the browse fails with the no-permission error);
- the sync state (`SyncEngine.State`: paired, revoked, needs update, unpaired);
- when it last reached the Hub;
- the Hub's answer to the file request.

| Case | What the tab shows | Action |
|---|---|---|
| **Kept on this phone** (taken here, or opened before) | The copy, at once, whatever the Mac's state | None |
| **Loading from the Mac** | "Loading from your Mac…" with progress ("2.4 of 8.1 MB": the size is in the snapshot's reference) | Cancel |
| **No network at all** | "You're offline." | Retry (automatic when the network returns) |
| **Cellular only** | "Join the same Wi-Fi as your Mac to load this snapshot." | Retry (automatic when Wi-Fi returns) |
| **Local Network access refused** | "Crescent needs Local Network access to reach your Mac." | Open Settings |
| **On Wi-Fi, Mac not found** (Mac asleep or off, Crescent closed, phone sync off on the Mac, or a different Wi-Fi) | "Your Mac isn't reachable. Open Crescent on your Mac, on the same Wi-Fi as this iPhone." The phone can't tell these apart, so the line names them all. | Retry (and automatic) |
| **Mac found but busy** (starting up, waiting for its keychain, a server error) | "Your Mac is busy. Trying again…" | Automatic, with the sync engine's back-off |
| **Too slow** (no progress for 20 s) | "Your Mac is taking too long to answer." | Retry |
| **Network changed mid-download** | Restarts once on its own; after that, as above | Retry |
| **File not on the Mac yet** (a snapshot just taken on another device) | "Still arriving at your Mac…" | Automatic |
| **File gone from the Mac** (for example the Mac's sync was restored from the Recovery Kit, which doesn't hold snapshot files) | "This snapshot's file is no longer on your Mac." If this phone still has the file, it puts it back on the Mac by itself instead. | Open Live Page, Delete Snapshot |
| **File damaged** (hash or decryption fails) | Fetched again once on its own; then "This snapshot couldn't be opened." | Retry |
| **Newer format** (the file's major version is newer than this app) | "Update Crescent to open this snapshot." | Update |
| **This iPhone was removed from the Mac** (revoked) | Snapshots kept on this phone still open. Others: "This iPhone isn't connected to your Mac any more." | Pair Again |
| **Sync paused for an app update** (needs update) | Kept snapshots open. Others: "Update Crescent to load new snapshots." | Update |
| **Never paired** | Only this phone's own snapshots exist; they open from the phone. The bar notes "Saved on this iPhone." | Pair with Mac (in the bar's menu) |
| **App relaunched on a snapshot tab while the Mac is away** | The same view, never a blank page | As above |

**Snapshots taken on the phone, before they reach the Mac.** The bar shows a small "Waiting to copy to your Mac" mark until the upload succeeds.
- **The Mac's snapshot storage is full** (`STORAGE_FULL`): "Your Mac's snapshot storage is full. This snapshot stays on this iPhone." It retries later; the limit is in Settings › Snapshots on the Mac.
- **Deleted before it reached the Mac:** removed from the outbox, and never sent.
- **The other devices don't see it until it reaches the Mac,** because the pin is published only after the upload.

**"Delete all snapshots" on the Mac while the phone was away.** When the phone hears of it:
- it deletes its copies of every snapshot that had synced;
- it never sends them back;
- a snapshot taken on the phone that hadn't reached the Mac yet is new, so it is kept and uploaded.

**What the phone keeps, so it works away from the Mac.**
- **Where.** Snapshots taken here or opened are kept in Application Support, not Caches, so iOS doesn't remove them without warning.
- **How much.** Up to a phone limit (default 1 GB, set in the app's Settings); the least recently opened go first, and only once they are safely on the Mac.
- **"Download snapshots"** (off by default) fetches every snapshot over Wi-Fi when the Mac is reachable, for reading on the go.

**Keys.** Each snapshot file has its own random key, carried in the snapshot's reference inside the encrypted sync data (desktop plan, section 6). Any phone that can see a snapshot tab can open its file. A phone paired later, after the Mac changed its sync keys, is not shut out of older snapshots.

## 5. Order of PRs (iOS session)

1. **Read and view.** Version 3 parsing, snapshot tabs, fetch and cache, the viewer and offline states. It needs the desktop's protocol PR (the `capture` group and blob calls in the core). It must ship to the owner's phones before the desktop publishes captures.
2. **Take.** The Snapshot tile, pre-check, extraction, screenshots, images, PDFs, writing, sealing, the outbox and upload. It needs the desktop's writer PR (C header) and extractor PR.

## 6. Tests

- **UI tests:**
  - the tile is present after Pin;
  - enabled on an article fixture, disabled with the right reason on a video file, a feed fixture and a loading page;
  - five tiles fit at the smallest width.
- **Capture on fixtures** (article, docs page with code and a table, page with a video and a canvas, PDF of 3 and of 40 pages):
  - the file is under the cap;
  - no script, no http(s) address outside `a href`;
  - the screenshots count matches.
- **Viewer:** a hostile snapshot (one that tries to load `https://` images, styles and frames) makes no request, checked with a content-rule-list report or a local test server that must see no hits.
- **Snapshot to:**
  - the popup lists the Spaces with the current one marked;
  - tapping one saves there;
  - Save as remembers the last choice;
  - Reader is disabled with its line on a page with no article.
- **Unavailable cases** (section 4), each with a stub Hub or none: no network, cellular only, Local Network refused, Mac not found, a busy Hub (500), a slow Hub (no bytes for 20 s), a missing file (404, new and old), a damaged file, a newer major version, revoked, and needs update.
  - In each, the right view and action is shown;
  - the view reloads by itself when the stub Hub comes back;
  - it is never blank after a relaunch.
- **Phone-taken snapshots:**
  - one taken without the Mac shows at once, uploads when the Mac comes back, and is published only after the upload;
  - `STORAGE_FULL` keeps it on the phone with the message;
  - deleting it before upload sends nothing;
  - after a "Delete all" from the Mac, synced copies go and the unsent one stays.
- **Keeping copies:** the phone limit evicts the least recently opened, never one that isn't on the Mac yet.

## 7. Decisions that affect the phone (with the desktop plan's defaults)

- **Snapshot tab:** an ordinary tab with a snapshot icon, movable anywhere, with Open Live Page in its bar and long-press menu (answered).
- **Signed-in pages:** saved without asking; never in private tabs (answered).
- **Limits:** 10 MB per snapshot, 50 PDF pages, 8 screenshots (answered). Snapshot storage lives on the Mac.
- **Images:** WebP, encoded by the shared core with a vendored libwebp (answered, on the image specialist's advice).
- **Mode:** Full Page and Reader, both in version 1, chosen in Snapshot to (answered: the owner wants Reader like Arc's on iOS).
- **Phone storage:** keep opened snapshots up to 1 GB by default, changeable in the app's Settings.
- **Downloads:** "Download snapshots" off by default.
