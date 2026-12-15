# Snapshots (plan, 2026-11-26)

Status: plan for the owner's approval, revised with the owner's answers of 2026-11-26. It replaces the earlier "saved copy of every pinned page" design (#128), which the owner turned down. Nothing here is built. The phone's half is in `docs/page-snapshots-ios.md`. Changes to `packages/protocol` need the owner's OK in their own PR.

## 1. What a Snapshot is

A **Snapshot** is a small saved copy of a page, taken on purpose. It keeps the page's text and ordinary images as they are, and turns everything else on the page (video, canvas, embeds, charts, widgets) into a screenshot. It is a light HTML file of our own (section 3) that reads well on a phone and on the desktop, whatever the original page did.

- **Taking one.**
  - Desktop: **Cmd+Shift+D**, "Take Snapshot" in the Tab menu, the command bar, and the tab's right-click menu. Each opens **Snapshot to** (section 7): pick the Space and **Save as Full Page or Reader**. **Cmd+Shift+D then Return** saves to the current Space as last time.
  - iPhone: a **Snapshot** tile next to **Pin**, in the sheet the chevron button at the bottom right opens (`docs/page-snapshots-ios.md`).
- **Where it shows.** A **snapshot tab**: a tab like any other, with a snapshot icon in front of its title so it's never mistaken for a live page.
  - **Where it lands.** In the Space chosen in Snapshot to: right after the tab it was taken from when that tab is pinned there, otherwise at the end of that Space's pinned items. Taking a snapshot means keeping something, so it starts among the kept tabs.
  - **Moving it.** The person can move it anywhere a tab can go: the pinned list, a folder, Favorites, a split, or Today. It then follows that place's rules like any other tab: a snapshot moved into Today is archived with Today, and until Today tabs sync (they don't yet), it stays on this Mac.
  - **Opening it** shows the saved copy, never the live page.
  - **The live page is one click away**, from:
    - a slim bar above the copy, "Snapshot · <site> · <date>", with **Open Live Page**;
    - the snapshot tab's right-click menu, **Open Live Page in New Tab**;
    - the command bar ("Open Live Page", while a snapshot tab is active).

    Each opens the original address in a new tab next to it.
  - **The source tab.** The live tab it was taken from is left as it was.
- **Where it is kept.** On the Mac, in the phone-sync Hub's store, encrypted. The iPhone fetches it from the Mac when it opens it, and keeps the ones it opened. A snapshot taken on the iPhone is uploaded to the Mac.
- **Only for pages that make a small file.** The command is disabled, with a short reason, for pages that can't: video and audio files, games, web apps, feeds, huge PDFs, browser pages (section 2).

Arc had nothing like this: its pins were addresses, and Easel captures were screenshots. Read-later services (Pinboard, Raindrop, Instapaper) keep copies on their servers. None of them keep a phone-sized, text-first copy on the person's own Mac.

## 2. Which pages can be snapshotted

Two checks, both on the device taking the snapshot:
- **A pre-check** from the tab's address, type and state. It is instant, and decides whether the command is enabled; its reason is shown on hover or in the menu.
- **A capture check** on the real page, with limits. When it fails, nothing is saved and the reason is shown as a toast.

| Page | Decision | Detected by |
|---|---|---|
| Article, blog, docs page, news story, single post | Allowed | Default |
| Page with some video, canvas, embeds or charts | Allowed; each such part becomes a screenshot (at most 8) | Elements found during capture |
| PDF up to 50 pages | Allowed: its text, plus page images only where needed (section 3.4) | Main-frame type `application/pdf` |
| PDF of 51–1000 pages, up to 200 MB | Allowed: first 50 pages, noted "Pages 1–50 of N" | Page count and size |
| Larger PDF | Refused: "This PDF is too large to save a small copy of." | Same |
| Scanned PDF (no text layer) | Allowed up to 10 pages as images, labelled "images only"; refused above | Under 50 characters per page over the first 5 pages |
| An image URL | Allowed: saved as a picture of the image as shown, with its file name. Refused over 25 MB (when the browser reports the size; otherwise the pixel limit decides) or 50 megapixels. SVG documents are refused | Type `image/*` |
| Video or audio file, download, binary | Refused: "Video and audio files are too big to save." / "This is a download, not a page." | Type `video/*`, `audio/*`, attachment |
| Page that is mostly a video (a video site's watch page) | Allowed only with 500+ characters of text (title, description), the player as one screenshot; otherwise refused: "This page is mostly video." | Video covering over 40% of the view, known player frames |
| Game, canvas or WebGL app, Flash/Ruffle, map | Refused: "Games and Flash can't be saved." / "Maps can't be saved." | Canvas over 50% of the view with under 300 characters of text; Flash or Ruffle elements |
| Web app (mail, docs editors, design tools, chat) | Refused: "This is an app, not a page, so it can't be saved." Published, read-only documents pass. | `role=application`, editable root, or over 15,000 DOM nodes with little text per node |
| Feed (timeline, front page, infinite scroll) | Refused: "This is a feed. Open one post to save it." Single posts are allowed. | Over 10 repeated cards and the page grows when scrolled; virtualized lists |
| Page that keeps changing (dashboards, tickers) | Refused: "This page keeps changing, so it can't be saved." | Text changing between two looks 2 s apart |
| Paywalled article | Allowed as shown, noted "Preview only" | Overlay over 50% of the view with subscribe wording; `isAccessibleForFree=false` |
| Cookie banners, modals | Removed from the copy | Fixed or sticky overlays over 30% of the view, `aria-modal` |
| Very long article | Allowed, cut at 250,000 characters, noted "Shortened" | Text length |
| Plain text, JSON, XML | Plain text up to 1 MB; JSON and XML up to 256 KB as a code block; RSS/Atom refused ("A feed, not a page.") | Type |
| Browser pages, extension pages, `view-source:`, `blob:`, `file:` | Refused: "Browser pages can't be saved." / "Local files can't be saved yet." | Scheme |
| Error page, page still loading | Refused or disabled: "This page didn't load…" / "Wait for the page to finish loading." | Committed error page; load state |
| Private window | Never offered | Profile |
| Signed-in page | Allowed like any other page, without asking. The snapshot is a static file, so viewing it later never needs signing in. | (no check) |

**Limits.** These are starting points, set generously on the owner's word so real snapshots can be observed first. Settings › Advanced › Snapshots lists every snapshot with its size, on this Mac only, with no telemetry.
- **File:** 10 MB cap. Nothing is reduced below that.
- **Text:** 250,000 characters.
- **Images:** 60, 500 KB each, 1000 px wide.
- **Screenshots:** 8, each at most 1000 × 2400 px, 16 megapixels in all.
- **Pictures in memory (desktop):** 100 megapixels in all, held at 1000 px wide. A picture that doesn't fit isn't taken, and the copy says pictures were left out.
- **PDFs:** the first 50 pages.
- **Capture time:** 20 s: settle 10 s, a scroll to load lazy images 5 s, writing 5 s.

**Over the 10 MB cap,** the snapshot degrades in this order, with a note in the copy when anything was cut:
1. lower image quality, down to 55;
2. lower image width, down to 800 px;
3. leave out the lowest images;
4. cut the text.

## 3. The format: Crescent Snapshot HTML 1.0

One self-contained `.html` file. Its version is `<meta name="crescent-snapshot" content="1.0">`. A reader refuses an unknown major version and ignores additions in a newer minor one.

### 3.1 It is rebuilt, never copied

The page is read into a list of typed blocks (section 4). A writer builds the file from those blocks, from its own fixed list of elements and attributes. Text is escaped, and addresses are checked. Nothing from the page's HTML or CSS is ever copied, so there is no page markup to scrub and no way for page CSS or script to get in. The earlier design's scrubber (branch `snapshot/core`, not merged) is retired. Its URL resolver and base64 helpers are reused.

### 3.2 Elements and attributes

- **Structure:** `html head meta title style body header main article section footer`.
- **Text:** `h1`–`h6 p blockquote pre code hr br`, the lists `ul ol li dl dt dd`, and the inline `a em strong sub sup small mark del ins kbd cite q time abbr`. `b`, `i` and `s` become `strong`, `em` and `del`.
- **Tables:** `table caption thead tbody tfoot tr th td`, each in a scrolling wrapper. Cut at 200 rows by 20 columns.
- **Media:** `figure figcaption img`. MathML is kept as it is (both engines draw it); KaTeX and MathJax keep their MathML or their TeX source.
- **Disclosure:** `details summary`.
- **Everything else** is flattened to its children or left out: layout `div`/`span`, forms, scripts, styles, frames, `svg`, `canvas`, `video`.
- **Attributes:**
  - `lang` and `dir`;
  - `a href` (http, https or mailto, absolute);
  - `img` with `src`, `alt`, `width` and `height` (`src` is a `data:` WebP, JPEG or PNG only);
  - `colspan`, `rowspan` and `scope`;
  - `ol start`;
  - `details open`;
  - `time datetime`;
  - `data-lang` on code;
  - writer-made heading ids.
- **Never:** `style`, `class` (apart from the writer's own) or `on*` attributes.

### 3.3 Layout, images and screenshots

- **One fixed stylesheet** in every file: readable at phone width, with a 42rem column on the desktop, light and dark, safe-area insets, scrolling code and tables, images that fit, and system fonts only.
- **The header.** Site name, title, source link and capture time, in a header block and in `meta` tags (`crescent-source`, `crescent-captured`, `crescent-site`).
- **Images.**
  - Embedded once each as `data:` URLs, at most 1000 px wide, as WebP, encoded by the shared core (section 9, decision 5):
    - lossy (quality about 75–80) for photos and video frames;
    - lossless for screenshots of text, UI, charts and flat graphics.

    Lossless is tried first for screenshots, and lossy is used when lossless comes out more than about 3 times the size.
  - The bytes come from what the page already loaded: the desktop's resource cache, or the phone's loaded image. Nothing is fetched again with the person's cookies. An image that can't be read that way becomes a screenshot of its own area. (The desktop's version 1 takes every picture as a screenshot of its area: section 8, step 3.)
- **Screenshots** of the parts that aren't text:
  - Each is written as `<figure class="shot" data-kind="video|canvas|frame|svg|embed|widget">`, with alt text from the element's label or the nearest heading, and an "Open original" link.
  - Taken with the page's sticky and fixed elements hidden.
  - On the desktop with DevTools `Page.captureScreenshot` (a clip, beyond the viewport, as `page_capture.cc` already does for full pages); on the phone with `WKWebView.takeSnapshot`.
- **Policy.** A `Content-Security-Policy` meta (`default-src 'none'; img-src data:; style-src 'unsafe-inline'`), and also the viewer's own (section 5).

### 3.4 PDFs

A PDF is not screenshotted from the viewer. Its bytes (on the desktop, the copy the viewer saves of the file it opened) are read with PDFium on the desktop and PDFKit on the phone. The copy holds:
- the text of the first 50 pages as headings and paragraphs;
- a cover image of page 1, 600 px wide;
- page images only for pages whose figures or tables the text loses (counted with the screenshots).

A scanned PDF keeps up to 10 page images. There's no text recognition in version 1.

A PDF with a password is refused ("PDFs with a password can't be saved yet."), even after it was opened with the password: the desktop viewer gives out its bytes still locked, and the password stays with the viewer. On the desktop, a file that takes over 40 seconds to read is refused too ("This PDF took too long to read.").

## 4. How a snapshot is made

1. **Pre-check** (section 2). The command is enabled or disabled, with its reason.
2. **The extractor reads the page.** It is one shared JavaScript file, `native/core/snapshot/extract.js`, run in an isolated world on the desktop (`ExecuteJavaScriptInIsolatedWorld`) and a `WKContentWorld` on the phone. The page can't see or change it.
   - It waits for the page to settle, scrolls once to load lazy images, hides overlays, and applies the capture check.
   - It walks the visible page, including open shadow roots, and returns JSON:
     - `blocks`: the typed text tree;
     - `images`: each image's address and area;
     - `shots`: each non-text part's id, kind, area and label;
     - the header details.
   - **Full Page** takes the whole visible page, with only pop-ups and cookie banners removed.
   - **Reader** takes the article only (headline, author, date, body text and its pictures, as in Arc's Reader on iOS). It is found by a scoring rule like the phone's Reader Mode (`ReaderArticle.swift`), moved into `extract.js` so both apps choose the same content. When no article is found, Reader is unavailable and says so.
3. **The app does the platform work.** It takes the screenshots, reads the image bytes, decodes and scales them to at most 1000 px, and hands raw RGBA to the core.
4. **The core encodes and writes.** One shared C++ library in `native/core/snapshot`:
   - it encodes each image to WebP with libwebp, lossy or lossless as section 3.3 says;
   - its writer builds Crescent Snapshot HTML from the JSON and the encoded images, with the budget applied.
   - The desktop compiles the writer directly and hands it Skia's WebP encoder, which is Chromium's copy of the same libwebp (Chromium asks new code to encode images through Skia), with the same settings. The phone links the writer and the core's libwebp encoder through `CrescentCore` with a small C header (`crescent_snapshot.h`), as it already does for the sync core.
   - One writer means one allowed list, never two copies that drift apart.
5. **Store and show.** The new snapshot tab appears in the Space.

## 5. Showing a snapshot

- **Desktop.**
  - The copy is served from `chrome-untrusted://crescent-snapshot/` (an ordinary, unprivileged renderer), with:
    - `Content-Security-Policy: default-src 'none'; script-src 'none'; img-src data:; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'; frame-src 'none'; sandbox`;
    - JavaScript off;
    - nothing but `data:` loaded.
  - It sits inside a `chrome://crescent-snapshot-viewer/` page, which draws the snapshot bar.
  - A link in the copy opens the live page in a new tab; `#` links stay in the copy.
  - Text can be selected and copied.
- **Phone.** See `docs/page-snapshots-ios.md`: a WKWebView with JavaScript off and http(s) blocked.

## 6. Storage and sync

- **In the synced tree.** A snapshot tab is an ordinary **pin or tab node with a `capture` group**: `{hash, bytes, key, capturedAt, mode}`. It is a pin where pins live and a tab in Today. Its `content` keeps the page's address and title, for "Open Live Page".
  - Being an ordinary node, it gets placement, folders, Favorites, splits, moving, Today, Trash and Archive for free on both apps, exactly as the owner asked ("treated equally").
  - The capture moves with the node, whatever it becomes.
  - "Snapshot" is the product word. The protocol says `capture`, because SPEC already uses "snapshot" for vault state.
- **The protocol change** (approved by the owner on 2026-11-26; still its own PR):
  - a `node.setCapture` op and the `capture` group, with `minReaderVersion` 3;
  - the blob routes below;
  - `STORAGE_FULL`.
  - A phone below version 3 stops syncing at the first capture (SPEC 3, 12). So the phone that reads version 3 ships first, and **no device publishes a capture until the owner says the phones are updated.**
- **Files on the Hub.**
  - `PUT`, `GET` and `DELETE /v2/blob/<hash>`: raw bodies up to 12 MiB, signed like every request (SPEC 10.1), and `GET /v2/blobs?after=<hash>&limit=<n>` to list them a page at a time, up to 1,000 per page, in hash order, with `more` while files remain (SPEC 8.8). Any paired device that is still a member may put, get or delete; the Recovery Kit's key and a removed device may not.
  - Sealing:
    - each file is sealed on the device with **its own random 256-bit key**: `nonce ‖ AES-256-GCM(key, nonce, aad = "crescent/v2/blob" 0x00 ‖ vault, file)` (SPEC 6.9; the hash is of the sealed bytes, so it cannot be inside them);
    - the key travels only in the snapshot's `capture` group, which is itself encrypted in the vault like all synced data;
    - `hash` is SHA-256 of the sealed bytes, which the Hub checks on upload.
  - **Why a key per file, not one derived from the vault key:** a device holds only the vault keys from the time it was paired (SPEC 8.5). Under a vault-derived key, a phone paired after the Mac changed its keys (for example after removing an old phone) couldn't open older snapshots. With the key in the reference, any device that can see a snapshot tab can open its file, and nothing is ever re-encrypted.
  - The Hub stores bytes it can't read.
- **Where the files are.** On the Mac, in the browser's data folder, whether or not phone sync is on. When it is on, the Hub serves the same store to the phones.
- **Space for snapshots.** The Mac is the person's own, always-on computer, so the default is generous: **20 GB**.
  - It can be changed in **Settings › Advanced › Snapshots**: 5, 10, 20, 50 or 100 GB, or No limit.
  - Whatever the setting, the store keeps at least 5 GB of the disk free. When the disk's free space can't be read, a new snapshot isn't kept.
  - Every snapshot file in the folder counts, including one the index lost track of: it is listed again from its own head.
  - When full, a new snapshot is refused with "Snapshot storage is full", and a link to Settings. Nothing is ever evicted on its own.
  - The same page shows storage used, every snapshot with its size (so sizes can be observed and the limits tuned), and "Delete all snapshots".
- **Order.** The file goes up first, and the pin's capture second. A device that finds a capture without its file treats it as "not here yet" and tries again.
- **Phone.**
  - It fetches a snapshot when opened, and keeps the ones taken or opened there, up to a phone limit.
  - It shows a clear reason and action for every case where a snapshot can't load (no network, cellular only, Local Network refused, Mac not found, a busy Hub, a file missing or damaged, revoked, and more). It reloads by itself when the reason goes away. See `docs/page-snapshots-ios.md`, section 4.
  - A snapshot taken on the phone is kept in its outbox and uploaded when the Mac is reachable. Its pin is published only after the upload succeeds.
  - A phone that still has a file the Mac lost (for example after the Mac's sync was restored from the Recovery Kit) puts it back.
- **Deleting.**
  - Deleting a snapshot tab (and emptying it from the Trash) deletes its file. The desktop works out which files nothing references any more and sends the `DELETE`s, because the Hub can't read the tree.
  - "Delete all snapshots" in Settings deletes every snapshot that has synced, on every device.
    - It is a synced counter, so a phone that was away deletes its copies when it hears of it and never sends them back.
    - A snapshot taken on a phone that hadn't heard of it yet, and not yet uploaded, is newer than the request, so it is kept.
- **Files on this computer that nothing uses.** Deleting a snapshot tab, or an Archive entry that expires (archived tabs are kept for 60 days), leaves its file in the Profile's `Crescent Snapshots/` folder. The browser looks once when it has started and its session is back, and then each day it runs (by the wall clock, also after the computer has slept), and deletes a file only when **all** of this holds:
  - Nothing refers to it. A reference is any of: a tab (its address or any page its back button reaches), a pin, a Favorite, a pin an import has not opened yet, a pin the Profile keeps while its window is closed, a bookmark, a page in an Incognito window, or a page in the closed-tab history (an Archive entry, a closed window, a pin given to the Archive at its saved address, a pin's saved address or kept address kept with a closed tab). A saved tab group is not a reference: it can hold only web addresses and the New Tab page, never a saved page's viewer address, and a tab that was in one is protected by its closed entry.
  - Nothing has referred to it for 30 days. The browser keeps a small note in the Profile's preferences, `crescent.snapshots.cleanup_note`: for each file nothing refers to, when it was first found so and how long it has been watched so. Only time the browser watched counts, with one allowance: a check adds the time since the last one, but at most two days, so the first check after a restart credits up to two days of the time the browser was not running. A computer that slept, or whose clock jumped forward, does not make a file look unused for longer than it was watched; a clock that went back adds nothing. A file something refers to again starts its 30 days over.
  - The file was written at least 30 days ago (a file with no time, or written in the future, is never deleted).
  - The browser sees everything it should: the session has been restored, a window holds its tabs, and the closed-tab history and bookmarks are read. If not, it makes no check at all.
  So an expired Archive entry's snapshot goes 30 days after the entry did, unless something else still refers to it. The Hub's pins, which will name files once step 5 is built, are added to the references then: nothing publishes a snapshot yet.
- **Cloud (later, paying users).** The same sealed files in Crescent Cloud, so they outlive the Mac. That is Crescent Cloud's work, after these steps.

## 7. Controls on the desktop

- **Cmd+Shift+D: Take Snapshot.**
  - Crescent inherits Cmd+Shift+D from Chrome's macOS table for "Bookmark All Tabs" (`chrome/browser/ui/cocoa/accelerators_cocoa.mm`). A Crescent patch moves it to Take Snapshot. Bookmark All Tabs stays in the Bookmarks menu, without a key.
  - All three keys are left-hand keys, and it sits beside Cmd+D (Pin).
  - It is a new command in `sidebar_commands.h` and listed in `settings_shortcut_catalog.h` as "Take Snapshot", so it can be changed in Settings.
- **Snapshot to.** Every way of taking a snapshot opens a small popup at the top of the sidebar, built like the phone's (and like Pin to there):
  - the Spaces, the current one selected; type to find one;
  - **Save as: Full Page | Reader** below, remembering the last choice (Tab switches it);
  - Return saves to the selected Space; Escape cancels.

  So **Cmd+Shift+D, Return** is the quick path.
- **Other places.** The Tab menu, the command bar ("Take Snapshot"), and the tab's right-click menu. When disabled, each shows the reason.
- **After taking one.** A toast, "Snapshot saved to <Space>", with Open. The snapshot tab appears where section 1 says, and can be moved anywhere.

## 8. Plan (desktop session; one PR at a time)

1. **Writer and encoder** (built: `native/core/snapshot`, its README has the input and output formats). JSON blocks to Crescent Snapshot HTML, with the budget, and the WebP encoder over libwebp, with the lossy or lossless choice.
   - Golden tests (JSON in, HTML out), hostile-input tests (text, addresses and labels that try to become markup), and the size budget.
   - The `crescent_snapshot.h` C interface for the phone.
   - CMake and a GN smoke.
2. **Extractor** (built: `native/core/snapshot/extract.js`). `extract.js` with the capture check, plus a test page set run headless in the desktop build: articles, docs, tables, math, a video page, a canvas page, a feed, an app.
3. **Desktop, local only** (built).
   - Cmd+Shift+D and the other commands.
   - Screenshots, image bytes and WebP.
   - PDFs with PDFium (built as a step of its own): the bytes the PDF viewer opened are read by `crescent/snapshot_pdf_reader.cc` in a utility process with the sandbox Chromium gives PDFium for printing (`crescent/snapshot_pdf.mojom`), never in the browser.
   - The snapshot tab: an ordinary tab carrying a local capture, with its icon, Open Live Page, and Settings › Advanced › Snapshots.
   - The `chrome-untrusted` viewer, with a hostile-file test.
   - Useful on its own, and nothing is synced.

   How version 1 differs from the plan above, and why:
   - **Pictures are taken as drawn.** Every picture is a screenshot of its own area at the screen's resolution (DevTools `Page.captureScreenshot`, in process), so nothing is fetched and no cache is read. A picture bigger than it is shown keeps the shown size.
   - **Settings › Advanced › Snapshots is a group in Settings › Advanced**, where it is seen at once: the space for snapshots, what they take now, each snapshot with its size and a Delete button, and Delete All (with a second step).
   - **Files are plain HTML** in the Profile's `Crescent Snapshots/` folder, like the rest of the browser's history on this Mac. Sealing with the per-file key comes with the Hub store (step 4).
   - **Deleting a snapshot tab leaves its file, for 30 days.** Files go at once from Settings. Otherwise the computer deletes a file in a Profile's `Crescent Snapshots/` folder only when nothing refers to it, nothing has for 30 days (counted over time the browser was running and watching, at most two days per check), and the file itself was written at least 30 days ago (issue #345, owner decision 2026-12-10; `crescent/snapshot_cleanup_policy.h`). The Hub's own cleanup of its sealed copies (step 4) is separate.
4. **Protocol** (owner's OK): the `capture` group and op at version 3 (on pins and tabs), the blob routes, `STORAGE_FULL`, the store on the Hub, quota and cleanup. Dormant: nothing publishes yet.
5. **Desktop through the Hub.** Upload, fetch, publish and apply captures, deletion and "Delete all". This waits for the owner's word that the phones from the iOS plan's step 1 are out.

The phone's steps (reading version 3 first, then the Snapshot tile and capture) are in `docs/page-snapshots-ios.md`, for the iOS session.

## 9. Decisions

Answered by the owner on 2026-11-26:
1. **The command:** Cmd+Shift+D, taken from Bookmark All Tabs (which keeps its menu item).
2. **The snapshot tab:** an ordinary tab, with a snapshot icon in front of its title.
   - It can be moved anywhere a tab can go.
   - It starts after its source tab, or at the end of the pinned items.
   - The live page opens from the snapshot bar, the right-click menu and the command bar (section 1).
3. **Signed-in pages:** saved without asking. Viewing a snapshot never needs signing in. Private windows still never offer the command: a private window promises to leave nothing behind.
4. **Limits:** generous to start, then observed. 10 MB per snapshot. A 20 GB default for snapshot storage, changeable in Settings (up to No limit), always keeping 5 GB of the disk free.
5. **Mode:** Full Page and Reader, both in version 1, chosen in Snapshot to. Reader is like Arc's Reader on iOS.
6. **Protocol change:** approved. The phone update that reads snapshots ships before the desktop sends any.

Decided on specialist advice:
7. **Image encoding** (the owner left it to us): WebP for every image, encoded once in the shared C++ core with libwebp: lossy for photos, lossless for text and UI screenshots.
   - **Why WebP:** lossy WebP is about 25–35% smaller than JPEG at equal quality, and lossless WebP about 30% smaller than PNG, keeping text crisp (Google's WebP studies). Both Chromium and iOS 14+ WebKit show it.
   - **Why in the shared core:** iOS's ImageIO can decode WebP but has no WebP writer. So the phone vendors libwebp (BSD-3, a few hundred KB) at the revision Chromium ships, and the core decides lossy or lossless, the quality and the width for both apps. The desktop runs the same libwebp through Skia, with the same settings.
   - **Not chosen:** HEIC (Chrome doesn't show it); AVIF (no native iOS encoder, and libavif adds several MB and encodes far slower).
8. **Per-file keys** (section 6), so phones paired later can open older snapshots.
