# Site icons travel with sync (design)

Status: design, 2026-12-09. Owner report: on a Mac that joined a Hub, synced pinned
tabs and Favorites show a globe until each page is opened; the owner expects their
icons to arrive with sync.

## Why it happens (verified by reading)

- No sync record carries a site icon. Pin `content` is `{url, title, icon? (≤ 64
  bytes), snooze?, capture?}` (`packages/protocol/SPEC.md` 6.1); nothing fills `icon`
  with an image (it is too small for one).
- The receiving Mac makes each synced pin an unloaded tab (`CreatePin`,
  `chromium/crescent/phone_sync_apply.cc` → `AddUnloadedSpaceTabs`,
  `space_menu.cc`) and calls `FetchStoredIcon` (`page_icon.h`), which asks the
  receiving Mac's own FaviconService (its `Favicons` database) for the page URL. That
  database has nothing for a page this Mac never opened. Rows draw through
  `LoadPageIcon` (`page_icon.h`): driver favicon → FaviconService → globe.
- The import path already solves the same problem locally: `browser_import_view.cc`
  (`IconsDecoded`) decodes icons in a sandboxed decoder (`favicon_import.h`), then
  `FaviconService::MergeFavicon` + `FetchStoredIcon` + `RefreshSpaces`.

## Proposal

### 1. Records in the `settings` collection (no new op, no reader-version bump)

Following the theme records (SPEC 6.11): plain `collection.put` / `collection.delete`
on `settings`, `scope: "all"`. A client that doesn't know them keeps and ignores
them, so phones and older desktops are unaffected and `minReaderVersion` stays 2.

| Key | Value |
| --- | --- |
| `icon.<img>` | `{"v":1, "png": <base64 of a PNG, ≤ 8 KiB decoded>, "size": <px, 16–64>}` |
| `iconpage.<page>` | `{"v":1, "img": <img>}` |

- `<img>` = first 32 lower-case hex of SHA-256 of the PNG bytes. Identical icons are
  stored once (most pages of a site share one).
- `<page>` = first 32 lower-case hex of SHA-256 of the page URL as the pin saves it,
  without its fragment. Keyed by page, not by site, because one site can show
  different icons on different pages (Docs and Sheets on the same host).
- The image is the sender's best stored icon for that page at 32 px (64 px on a
  2× screen if stored), re-encoded to PNG by the sender; never fetched from the
  network for this purpose.

### 2. Which pages

Only pages a person keeps: pins in Spaces and folders, Favorites, and pins in
splits under them. Not Today tabs, not the Archive, not Trash.

### 3. Who sends, and limits

- Any desktop that has the icon in its FaviconService sends it when a page it
  holds has no `iconpage.` record yet, or the record names another image and this
  Mac's stored icon is newer (it opened the page since). One command per batch of
  up to 32 pages (records only), actor `{"type":"user","name":"icon-sync"}`.
- A joined desktop may send these keys: extend the joined-desktop allowlist (SPEC
  6.11 last bullets, and the client check where it queues and before it sends) with
  `^icon\.[0-9a-f]{32}$` and `^iconpage\.[0-9a-f]{32}$`.
- Budget: at most 2048 `iconpage.` records, 1024 `icon.` records and 3 MiB of icon
  payload per vault; a client never sends past them, nor a command that could take
  the state past its budget (SPEC 6.8).
- Clean-up: the Hub (only the Hub, to avoid races) deletes `iconpage.` records whose
  page no pin or Favorite holds any more, and `icon.` records nothing names, in one
  command, at most once a day.

### 4. Receiving

- After a sync round applies (`mac_sync.cc` `ApplyStep`), for each pin or Favorite on
  this Mac whose page has an `iconpage.` record and whose FaviconService has no icon
  for the page: decode the PNG in the same sandboxed decoder the import uses, check
  size and type, `MergeFavicon(page_url, synthetic icon url, kFavicon, png, size)`,
  then `FetchStoredIcon` on the matching tabs and `RefreshSpaces`.
- The icon URL given to MergeFavicon is a fixed synthetic one per image
  (`crescent-sync-icon://<img>`), so the next real visit replaces it.
- Records are untrusted input: wrong shape, a PNG that doesn't decode, or bigger
  than the limits → ignored.
- Never overwrites an icon this Mac already has for the page.

### 5. Privacy

An icon is not a cookie or site storage (AGENTS.md rule unaffected). The journal
is sealed end to end; the Hub stores what it can't read. The page key is a hash
of the URL, but the URL itself already travels in the pin.

### 6. Out of scope

Phones drawing these icons (iOS shows letter tiles today); fetching icons from the
network for pages no desktop has opened; the Profile/Space icon dots in the footer
(fixed in the Space row PR).

### 7. Tests

- `native/core/sync` vectors: record shapes, a joined desktop may/may not send,
  budget refusal, clean-up command.
- Smoke: page key normalisation (fragment dropped), image hash, which pages
  qualify, receive skips a page that already has an icon, rejects bad records.
- Live: Hub Mac with pinned tabs and Favorites opened at least once → a fresh Mac
  joins → icons show in the sidebar and the Favorites grid without opening the
  pages.

## 8. Revisions after Astra's design review (2026-12-09) — these override 1–7

1. **Size.** A `settings` value is at most 4,096 bytes of canonical JSON
   (`schema/common.json`). v1 sends one fixed **32 px** PNG per image, downsampled
   and re-encoded by the sender, skipped if the whole value still doesn't fit.
   `icon.<img>` = `{"v":1,"size":32,"png":<canonical base64>}`. No parts.
   Commands that carry these records keep `minReaderVersion` 2. SPEC gets a new
   section (numbered after the open-tabs work in #217 if that merges first) with the
   shapes; JS and native vectors, plus a snapshot-and-tail round trip.
2. **Profile isolation.** `<page>` = first 32 hex of SHA-256 of
   `"<synced Profile id>\n<canonical saved URL>"`; canonical URL: http(s) only,
   credentials and fragment stripped, query kept; UTF-8 vectors in the spec. The
   sender reads the icon of that exact page in that Profile only. Clean-up walks
   confirmed ancestry (folders and splits under Archive or Trash are not kept).
   iOS keeps its own visited-icon cache local; phones ignore these records.
3. **Writers.** v1 publishes only *missing or broken* mappings, from icons the
   sender really has stored; pending duplicates are suppressed; journal order
   settles two first writes. No "fresher artwork" rule. A joined desktop may send
   exact v1 **puts** (checked at queue and send); only the Hub desktop sends
   deletes (clean-up). Batches capped by encoded command bytes (128 KiB) and op
   count (256), writes and clean-up alike. The 16 MiB preflight counts pending
   writes, base64 and row overhead; a `STATE_FULL` op is retried when space
   returns. Clean-up rechecks confirmed references, waits a grace period
   (7 days unreferenced), and never touches a record with an unknown `v`.
4. **Receiving, both desktop roles.** Read icon settings explicitly and reconcile
   once after the last apply chunk of a round (also settings-only rounds), and
   when a linked Profile opens; wire the Hub desktop's own apply path too. Merge
   for each exact saved page URL (and local fragment variants). Then refresh the
   matching unloaded tabs in every window through the existing stored-icon
   callback (0004 patch), which checks the visible entry and invalidates the tab;
   a loaded pin away from its saved URL keeps its visible icon. Test the
   Favorites grid and sidebar before any navigation.
5. **Decoding.** Before anything is decoded: exact shape, canonical base64, byte
   length, hash matches `<img>`. In the sandboxed decoder: PNG signature, IHDR
   width = height = 32, pixel/output limits checked before allocation, bounded
   work. Pixels come back and are re-encoded for `MergeFavicon`, as the import
   does.
6. **Synthetic icon URL.** Verify on our Chromium build with a test: the synthetic
   icon reads back after restart, and a visit to a page that declares a different
   icon replaces it.

## 9. Implementation notes (2026-12-09, branch `desktop/sync-favicons`)

Where the code differs from, or settles, a point of sections 1–8:

- **Reading the vault.** `DesktopHub` and `DesktopReplica` answer a new action `iconRecords` (`{"held":true}` adds the pages the confirmed state keeps, for the Hub computer's clean-up). A joined
  computer's `command` is queued and then sent with `sync`, as theme commands are.
- **Page keys.** A page is looked up under its address as the browser holds it (`DisplaySpec`, what the snapshot carries) and under `GURL::spec()` of it (two keys; the first is where a mapping is written).
  The vault's own spelling of a pin is **not always the browser's**: a pin made on a phone keeps the phone's spelling in the vault (the publisher remembers the browser's form beside it), and the Hub's
  `HeldIconPages` keys the vault's spelling. So the two are not equal in general (section 10 item 6): a mapping is written under the browser's spelling, read under both of the browser's spellings, and the Hub
  computer's clean-up also counts the pages its own browser holds under both spellings as held. Nothing else about the address is guessed.
- **Which icon the sender takes.** The largest picture the icon store holds for the exact page (`GetRawFaviconForPageURL(page, {kFavicon}, 0, false)`: size 0 gives the largest, with its true pixel size, and no
  fallback to the host), only if it is at least 32 px across (section 10 item 5); decoded, scaled down to 32 px if larger, and encoded again (`gfx::PNGCodec`), never the stored bytes. One that does not fit 3,051 bytes
  is not sent. An icon whose address is the synthetic one is never sent back. It is made only for a page the vault has no working mapping for.
- **Clean-up.** The grace period is kept in `Crescent Icon Sync.json` in the user data directory (Hub computer only), with the time of the last pass (written at most hourly); after a gap of more than 2 days between
  passes what it remembers of "unreferenced since" is dropped (section 10 item 8). An image only the pages being deleted in the same run name is deleted with them. Nothing is
  deleted while any `iconpage.` record is of a later format (what it names is not known).
- **Passes.** A pass runs at most every 30 s, after a round, a window opening or an earlier pass that had more to write; it does nothing when the vault's icon records (and this computer's waiting icon commands)
  and the pages are as the last complete pass left them (a look at everything is made every 10 minutes regardless, which also forgets what was settled). A page the store has an icon for and the vault a mapping for is not
  looked up again while the mapping stays. The vault's answer is read and hashed on a worker thread (section 10 item 1).
- **Patch 0004 is unchanged.** The repaint calls `ShowSavedLook` (the stored-icon callback) for every window's tab whose visible address is a page that was given a picture, then `RefreshSpaces`.
- **Not decided here, left as the design has it:** phones ignore these records; no icon is fetched from the network.

## 10. Revisions after code review (2026-12-10, branch `desktop/sync-favicons`) — these override 9 where they differ

1. **Work off the UI thread.** The vault's `iconRecords` answer is parsed (`ReadIconRecords`: SHA-256 of every image, base64) and hashed on a ThreadPool task; only the result comes back. The "nothing new" cache is
   keyed on the records and this computer's waiting icon commands (`RecordsFingerprint`), not the answer text, which also carries `stateBytes` and `held` and changes with every edit. `PngFor32` (decode, scale,
   encode) runs only for a page the vault has no working mapping for (`!IconFor(records, keys)`).
2. **Headroom.** Icon writes never take the synced state past `budget - 2 MiB` (14 of 16 MiB), a fixed constant (`kIconStateHeadroomBytes`, `limits.stateHeadroomBytes` in the vectors); the rule "or 75%" was not
   taken, because a fixed amount does not shrink the room for a person's own data as the budget changes. SPEC 6.12 says so.
3. **Receiving never overwrites.** The chromium pin has `FaviconService::SetOnDemandFavicons` (checked at revision `96c4a273`, `components/favicon/core/favicon_service.h`): the backend's
   `CanSetOnDemandFavicons` is read in the same task as the write and refuses when the address has an icon of the type (expired or not) or any unexpired icon. Each merge target (the saved address and the
   address without its fragment) is offered separately, so a visit between the lookup and the write, and a real icon on the fragment-less address, are both left alone. On-demand icons are stored expired,
   so a real visit replaces them, and carry a last-requested time (the store may evict them if they are never touched; the next pass sees a page without an icon and the vault's mapping and gives it again).
   `site_icon_store_smoke` covers a real icon present (not overwritten), a visit after the lookup, an address with a fragment, and an out of date real icon.
4. **A picture that does not decode** is remembered for the session (by image id, only when the sandbox answered the batch and left it out) and not offered to the decoder again.
5. **Blurry icons.** The sender asks for the largest stored picture (`GetRawFaviconForPageURL`, size 0) and sends nothing when it is under 32 px across: a 1x computer's 16 px icon would be enlarged.
6. **Key spelling.** The snapshot's address and the vault's are not always equal (see section 9, Page keys), so this is not "proved equal": a mapping is written under the browser's spelling, read under both, and
   the Hub computer's clean-up counts its own browser's pages as held under both spellings besides the vault's. SPEC 6.12 clean-up says so.
7. **Settled pages** are forgotten on the 10-minute full look (`FullLookDue`), so a page whose icon was deleted by the person is looked up again.
8. **Clean-up memory.** The time of the last pass is saved (at most hourly); when it is older than 2 days (or unknown, or in the future) the "unreferenced since" memory is dropped, so a Hub that was moved
   away and back starts the 7 days again.
9. **Linked folders** are read from `MacSync::LinkedFolders()` as each pass begins (made public); the round callback no longer carries them, and the unused `joined_` is gone.
10. **Downgrade.** See docs/implementation-status.md.
