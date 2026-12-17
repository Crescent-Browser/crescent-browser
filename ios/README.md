# Crescent Mobile for iOS

Native Swift, UIKit shell, SwiftUI sidebar/Spaces/settings, WebKit pages. Issue #63.
Minimum iOS 17.0; WebExtensions only on iOS 18.4+. See `plan.json` DEC-IOS.

## Build and test

```sh
brew install xcodegen
cd ios
xcodegen generate                      # the .xcodeproj is generated, never committed
open CrescentMobile.xcodeproj          # or:
xcodebuild -scheme CrescentMobile -destination 'platform=iOS Simulator,name=iPhone 17' \
  build CODE_SIGNING_ALLOWED=NO

# Unit tests (model, outbox, persistence, real-WebKit Profile isolation, relaunch restore, blocking). Signed to run locally: an unsigned app
# has no Keychain, which the sync tests use
xcodebuild -scheme CrescentMobile -destination 'platform=iOS Simulator,name=iPhone 17' \
  test -only-testing:CrescentMobileTests CODE_SIGN_IDENTITY=- CODE_SIGNING_REQUIRED=NO

# UI tests drive the real app against a local page server
python3 -I Tools/test-server.py 8765 &
xcodebuild -scheme CrescentMobile -destination 'platform=iOS Simulator,name=iPhone 17' \
  test -only-testing:CrescentMobileUITests CODE_SIGNING_ALLOWED=NO

# The C++ core package alone, on the computer
(cd Packages/CrescentCore && swift test)
```

### Testing on a real iPhone

`Tools/device-rig/` is the rig for the real phone against the desktop's headless Hub (`crescent_dev_hub`): the Hub, a throttling proxy, a control page, a snapshot seeder and the
traps found so far (the USB cable is a network path; fresh snapshots every round). `docs/device-test-plan.md` lists the edge cases for a round against the real macOS browser, and which
have been run.

### App Store screenshots

`docs/store-screenshots/` holds real captures of the app (no mock-ups), made by `CrescentMobileUITests/StoreScreenshotTests`:
iPhone 1206x2622 (iPhone 18 Pro Simulator) and iPad 13-inch 2064x2752 (iPad Pro 13-inch (M5) Simulator), 8-bit, no alpha.
The pages are local demo articles from `Tools/test-server.py` (`/demo/<name>`), so the address bar reads `127.0.0.1`; the
setup is the DEBUG-only launch argument `-uitest-store-demo`. To regenerate (each PNG is ~0.3 to 0.8 MB, so commit them
only for a release):

```sh
python3 -I Tools/test-server.py 8765 &
xcrun simctl boot "iPhone 18 Pro" && xcrun simctl status_bar "iPhone 18 Pro" override --time 9:41 \
  --batteryState discharging --batteryLevel 100 --wifiBars 3 --cellularBars 4
xcodebuild -scheme CrescentMobile -destination 'platform=iOS Simulator,name=iPhone 18 Pro' \
  test -only-testing:CrescentMobileUITests/StoreScreenshotTests/testIPhoneSet CODE_SIGN_IDENTITY=- CODE_SIGNING_REQUIRED=NO
# the same for "iPad Pro 13-inch (M5)" and testIPadSet; PNGs land in /tmp/crescent-store-shots/<iphone|ipad>/
```

**Physical iPhone:** copy `Config/Base.xcconfig` pattern into `Config/Local.xcconfig` (not committed) with
`DEVELOPMENT_TEAM = <your team id>` and, if the bundle ids are taken, a suffix.

## Tab cards and address entry

Hold a Today card in the carousel or grid and choose **Pin to…** to file that tab in a Space or folder.
An open pin offers Unpin, Remind Me and, when scheduled, Wake Now. **Move to Space** shows the current
Space as a heading and lists the other Spaces by name and Profile. Moving between Profiles reloads the
page with the destination Profile's website data. The computer may skip a pin moved across Profiles.
Separate a split before organizing its panes. Private cards offer Open and Close Tab.

An address shows a globe and Open followed by a separate Search row. A local cached icon can replace the
globe after visiting that exact address. Plain words show Search first. Earlier searches and suggestions
appear before matching tabs and pins. The arrow keys move through these choices. Return opens an address
or searches the exact text if no row is selected.

**Search suggestions** sends eligible typed terms to the selected engine after a 300 ms pause. Normal tabs
default on. **Also in Private Browsing** defaults off. Complete addresses and pasted text never start a
suggestion request. Earlier searches remain on the device, and the Private side has no earlier searches or
visited icons. An ordinary visit can request a declared image from the same site, without credentials.
**Clear Earlier Searches** removes the chosen Profiles’ terms. Profile **Clear Browsing Data** removes terms
and visited icons. See [the privacy contract](../docs/privacy.md). Before the next TestFlight or store build,
the owner must confirm the App Store privacy answers and each enabled provider’s retention.

The shared classifier and ordered-row policy have a portable test. Install ICU development libraries
(`brew install icu4c` on macOS or `apt install libicu-dev` on Debian/Ubuntu), then run from the repo root.

```sh
cmake -S . -B build/address-policy -DCRESCENT_CORE_ONLY=ON
cmake --build build/address-policy --target crescent_address_input_test
ctest --test-dir build/address-policy -R '^crescent_address_input$' --output-on-failure
```

## Decisions

- **Spaces are deleted on the desktop only** (owner, 2026-11-25). The phone creates and edits Spaces but offers no Delete Space (nor Delete
  Profile); a Space deleted on the desktop leaves the phone by sync. Later mobile apps (Android) follow the same rule.
- **A Profile deleted on the desktop takes its logins with it at once** (owner, 2026-11-28). Deleting a Profile is permanent on the desktop (Settings › Profiles ›
  Remove: "This cannot be undone") and Arc has no way back either (the owner checked), so the phone erases that Profile's cookies, site data and caches as soon as it drops the
  Profile, without waiting for the Hub to let go of its Trash record. A Profile that still has anything open, archived, pinned or filed in it on the phone is kept until that is gone, and the phone's last Profile is always kept.

- **Project file: XcodeGen** (`project.yml`). `.pbxproj` is generated, so it cannot conflict.
- **Swift 6 language mode**, strict concurrency complete (UI tests stay on Swift 5 mode; XCUITest
  expectations are not Swift 6 clean).
- **Bundle ids** (decision DEC-IDS; the full scheme, rules and reasons are in [`docs/identifiers.md`](../docs/identifiers.md)):
  app `com.crescentbrowser.ios`, Share extension `com.crescentbrowser.ios.share`, App Group
  `group.com.crescentbrowser.ios`, background refresh task `com.crescentbrowser.ios.sync`. The App Store Connect record
  (Apple ID 6838622148, recreated 2026-11-24) uses `com.crescentbrowser.ios`, and that ID cannot change once a build is uploaded. The macOS
  app is `com.crescentbrowser.macos` and Android will be `com.crescentbrowser.android`: siblings, not children of
  this ID. Never put an iOS identifier under `org.crescent.*`. If you rename any of these, change every row of the table
  in `docs/identifiers.md` that names it.
- **Privacy manifests:** the app and the Share extension each carry a `PrivacyInfo.xcprivacy`. Both declare `UserDefaults`
  (reasons `CA92.1`, `1C8F.1`) and no tracking; the app's also declares system boot time (`35F9.1`, the elapsed time between two events in the app: the sidebar's carry
  gesture reads `ProcessInfo.systemUptime`). The app's declares what the Crescent account collects: Name, Email Address
  and User ID, linked to the person, for App Functionality only; the Share extension collects nothing. The published App Store
  label also declares usage analytics and crash and performance data, which the app does **not** collect yet (issue #104;
  see the open items in [`docs/identifiers.md`](../docs/identifiers.md)). Add the collected data types
  to both manifests in the same change that adds the collection. Re-check them when code starts using file timestamps, system uptime or boot time (a monotonic clock for the
  route planner would need `35F9.1`), disk space, or the active keyboard, or when a dependency or analytics is added.
- **Profiles:** one `WKWebsiteDataStore(forIdentifier:)` object cached per Profile UUID (`ProfileStores`).
- **Tab model:** Swift-owned `TabStore`; one `WKWebView` per live tab (`WebEngine`, `TabSession`).
  Sessions are kept across reorder and Space switches (no reload) and rebuilt from
  `WKWebView.interactionState` after a relaunch or memory eviction.
- **Share extension** writes `OutboxCommand` files into the shared App Group `outbox/` directory; the app
  imports them when it becomes active. When the sync core lands, this directory drains into the core's outbox.
- **Content blocking:** `WKContentRuleList` compiled from bundled JSON in `CrescentMobile/Resources/ContentBlocking`:
  EasyList, EasyPrivacy and the EasyList Cookie List (about 123,000 rules, converted by `Tools/blocklists/convert.py`, refreshed
  with `Tools/blocklists/refresh.py`, described by `manifest.json`, under CC BY-SA 4.0: see `LICENSE.txt` and `NOTICE.txt` beside them).
  The old seed lists stay as `*-seed.json`, a last resort if a full list cannot be compiled. Pages wait for the lists for at most
  2 seconds; each list is attached to open tabs as it becomes ready.
  `CookieScrollFix` undoes the scroll lock a hidden cookie banner leaves behind (own content world, main frame only, asks the phone at each load).
  **Per-site switch:** the page sheet's Display Options has "Turn Off Blocking on This Site" (`SiteBlocking`: per Profile, by the exact host
  without `www.`; the lists are taken off that tab before its next top-level load, `TabSession.willNavigateMainFrame`; a site embedded in another page
  stays blocked; a change made in a private tab is never written down and ends with the Profile's private tabs). Settings › Global Site Settings ›
  Sites With Blocking Off lists and removes them; Clear Browsing Data and deleting a Profile forget them. A list in `<container>/ContentBlocking/<name>.json` overrides the bundled one, so lists
  can be delivered separately from the app once a channel exists; an override that does not compile is passed over
  for the bundled list. WebKit's compiled form of each list is kept under an identifier that carries a hash of its
  text, so a launch looks it up and compiles only a list whose text is new (stale ones are removed). The plan for
  real lists, cookie banners, a per-site switch and updates is `docs/content-blocking.md`; `ContentBlockingTests`
  proves in a real web view that each switch stops its own kind of request. `Tools/test-server.py` serves
  `/blocking`, a page for checking the app's own lists by eye (it needs the internet).

## The browsing chrome (Arc for iPhone)

The phone follows Arc for iPhone and the desktop's design system ("Prism": `chromium/crescent/appearance.h`, `design/tokens.json`;
`UI/Prism.swift` has the void and ink scales, the accent and the radii).

- **Bar** (`BottomBarView`): the tabs button on the left, **+** in the middle, a chevron on the right. It shows no address; it collapses to the
  page's host while a page scrolls. Swipe it sideways to move between tabs, up for the tab switcher. In the tab switcher the desktop
  button opens the Spaces page; touched and held, it opens a menu of every Space above it (slide and let go on one). With no tab open the
  window says "No open tabs" (there is no empty new-tab page; + opens a tab).
- **Pin to** makes a pin of the page in the chosen Space or folder and leaves the tab open (a pin and a tab are separate things, as on Arc);
  the same page pinned to the same place again is not duplicated. Cmd+D on a keyboard still moves the page between Today and the pins, as
  on the desktop.
- **+** opens the search sheet (`AddressEntryView`) over the lower part of the page, on top of the keyboard. Nothing is opened until the
  person goes somewhere; recent tabs show while the field is empty, and open tabs, pins and Favorites of every Space match what is typed.
- **Chevron** opens the page sheet (`PageActionsView`), laid out as Arc's: the address row (back and forward at its left end, the host in the
  middle (tap it to type another address), copy link and reload at its right end); five tiles (Find on Page, Reader Mode, Pin, Snapshot, Share);
  Display Options (Page Zoom, desktop site); Favorites and the page's extension actions; Close Tab and Settings. Copy Link closes the
  sheet and says "Link copied" above the bar.
- **Reader Mode** (`ReaderArticle`, `ReaderView`): a script in the app's own content world reads the article's title and text blocks
  (headings, paragraphs, list items, quotes, code; not menus, headers or footers); they are shown in a serif face with a text size the
  person picks. A page with too little article text says Reader isn't available. Nothing leaves the phone.
- **Tab switcher** (`TabSwitcherView`): the phone's tabs as a deck of cards over the dark ground, lit by the current Space's colours: the
  card in the middle on top, the others tucked under it on either side (most of each covered once there are more than two tabs). The phone's tabs
  are its Today tabs of every Space as one list (`TabStore.phoneTabs`), oldest first: they are this phone's own (Today tabs never sync), and
  each keeps its Profile's cookies and site data. A new tab opens in the Profile of the page on screen. Tap a card to go back; swipe it up,
  or touch and hold it, to close it. Pictures (`TabSnapshots`) are taken when the person leaves a page and when the switcher opens, scaled down and kept
  in Application Support (left out of backups; not Caches, which an update may empty: the owner's private tabs lost every picture on a reinstall, 2026-12-01, and an earlier
  version's pictures in Caches are moved over); closing a tab and Clear Browsing Data delete them. Along the bottom: Spaces, +, Settings.
- **Spaces sheet** (`SidebarView`, `.spacesSheet` layout): the desktop's Spaces one at a time over their colours: Favorites, pins and
  folders, the Space's open tabs under **Today**, **New Tab and New Folder** as two buttons at the end of the list (New Folder asks for the name first and makes nothing on Cancel) (owner, 2026-12-01: they were in the ••• menu, and a Space with nothing pinned looked empty and as if it could not take a tab; New Tab opens a tab in this Space and so in its Profile, New Folder asks for the name at once), a ••• menu (Edit Space, All Snoozed, Archive, Settings), and every Space's icon along the bottom. **All Snoozed** (`AllSnoozedView`, `TabStore.allSnoozed`; `docs/plans/all-snoozed-list.md`) is one list of every sleeping pin of every Space and Profile, soonest first, with "Space › Folder" under each title (the Profile in front when there is more than one); tap opens and wakes a pin, swipe offers Delete, Wake and Unpin; on iPad the sidebar footer has the same button. Looking at another Space does
  not change the page on screen. On an iPad the same tree stays a column beside the page.
- **Icons**: the desktop gives Spaces and Profiles an emoji. `SpaceGlyph` draws an emoji as text and an SF Symbol name (Spaces made by older
  phone builds) as a symbol; new Spaces made on the phone get an emoji, which is what the desktop accepts. A Profile's emoji is shown, never
  edited or sent by the phone.
- **Not shown yet:** a Space's colours from the desktop. The desktop keeps them on the desktop (its collector sends no `meta.theme`), so a
  synced Space shows the phone's own colours until the desktop sends them (see the issue for the desktop).

## Snapshots (docs/page-snapshots.md, docs/page-snapshots-ios.md)

A Snapshot is a small saved copy of a page, taken on purpose: text and ordinary pictures kept, everything else (video, canvas, widgets) as screenshots. **This build
reads the snapshots the desktop publishes (reader version 3), and takes and shows them on the phone**; nothing is uploaded or published by the phone.

- **The tile.** *Snapshot* sits after Pin in the page sheet. Where a page cannot be saved it is dimmed and a tap says why in one line (`SnapshotPrecheck`: the
  address, the type, whether it is loading; then the extractor's own check for a game, an app, a feed, a page that keeps changing). Tapping it opens **Snapshot
  to**: the Spaces (the current one marked), then **Save as** Full Page or Reader (Reader is off, with "No article found on this page.", when the page has
  none; the last choice is remembered). Tapping a Space saves there at once.
- **Taking one** (`SnapshotTaker`). A web page: the shared `native/core/snapshot/extract.js`, bundled as it is, runs in a `WKContentWorld` of its own and returns
  the writer's JSON with the pictures it needs; `SnapshotShots` takes each as a screenshot (the page is scrolled a screen at a time, fixed and sticky elements
  hidden, the page put back after) and decodes it to straight RGBA, at most 1000 pixels wide. A PDF is read with PDFKit (`SnapshotPDF`: the text of the first 50
  pages, a cover, a picture of a page where it has figures, scanned pages as pictures) and a picture's own address as one figure (`SnapshotImagePage`); their bytes
  come from the web view's own copy, else an ephemeral fetch with no cookies. The JSON and the pictures go to the shared core through `CrescentCore`
  (`SnapshotCore.write`, `native/core/snapshot`), which encodes WebP with libwebp (vendored in `Packages/CrescentCore/Sources/CWebP`, at the revision Chromium ships)
  and writes Crescent Snapshot HTML. Swift never writes snapshot HTML itself.
- **Keeping one.** The file is kept in Application Support/Snapshots (`SnapshotStore`; not Caches, so iOS never removes one without a word), and a tab holds it
  (`Node.capture`): a pin in the chosen Space, right after the tab it was taken from when that is a pin there, otherwise at the end of the pins. It is an ordinary
  pin otherwise: it can be moved, favorited or closed into the Archive, and deleting it deletes the file. One that is only on this phone is kept out of the synced
  tree (`SnapshotCapture.Remote.onHub` false) until its file is on the computer.
- **Showing one** (`SnapshotViewer`, `TabSession.isSnapshot`). A `WKWebView` with JavaScript off, a non-persistent data store and a content rule list that blocks
  every `http(s)` load; the core checks the file first (`SnapshotCore.inspect`: not a snapshot is "couldn't be opened", a newer major version is "update Crescent").
  Links open the live page in a new tab, `#` links stay in the copy, nothing else navigates. A native bar above it reads "Snapshot · site · date" with **Open Live
  Page**, which the tab's long-press menu also has. A copy that cannot be shown says why, with Open Live Page and Delete Snapshot, never a blank page.
- **A file shown by the browser** (`FilePage`, `FileBarView`, `TabSession.filePage`/`downloadFile`). A PDF, picture, video, audio or text page has no buttons of its own, so a small
  frosted **Download** button floats at the top right of the page (quiet: no colour of its own; away while the file is read downwards, back on the way up and at the top, as the bottom
  bar's collapse works) and the page sheet has a "Download PDF" row; both save the file to Downloads the way a link to a file is saved (owner, 2026-12-01: a PDF from file-examples.com
  could be read but not saved, and the first bar was too loud). A web page, a Snapshot and a failed page have neither.
- **Saved files** (`FilesApp`, `BrowserViewController.noteDownload`). The toast "Downloaded “name” · Show in Files" can be tapped (it stays 6 seconds): the Files app opens at
  Downloads through a `shareddocuments://` link with the folder's path (undocumented by Apple, as the Settings › Downloads menu's "Show in Files" always used; where it does not open,
  the Files app's first screen is opened). The app's Info.plist has `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace`, so Documents is under On My iPhone › Crescent. The
  Simulator's Files app opens but draws black, so where Files lands could only be checked on a real phone.
- **Which Space a tab is in** (`TabStore.placeLabel`, `TabStore.phoneTabs(in:)`). With several Spaces the tab switcher is one Space's at a time (owner, 2026-12-02; it listed every Space's
  tabs as one deck, with the Space's icon on each card): a row of the Spaces above the + (round icons, Profiles apart by a rule, the one shown ringed and named under the row with its
  Profile) chooses whose tabs the deck shows. Tap an icon or drag the row sideways to slide between Spaces. With Reduce Motion, the decks fade. The "N Tabs" count (it counts the pins too), the open pins (Favorites belong to the Profile and show in every Space) and the colours follow the selection. It opens on the
  Space of the page on screen; choosing another also moves the window's Space, so the + opens its new tab there. Closing a card in the switcher lands on another tab of the Space shown, or on none, and the window stays in the Space (it used to land on the next of the phone's tabs in any Space and the switcher jumped there, owner, 2026-12-02). The Private side has no row (a private tab belongs to a Profile, not to a
  Space), and with one Space there is no row. The pins and Favorites open on this phone are cards in the same deck (owner, 2026-12-02; they were a row of pills above it): Favorites at the head, then the pins in the order the Spaces panel lists them, ahead of the tabs, each with a pin (a star for a Favorite) in the row of its name, after the name (owner, 2026-12-02: it was first on the corner of the picture); the card has the picture of its page, like a tab's (a pin that is open is captured when it is left and when the switcher opens, and its picture is kept while it is open and deleted when it is closed: `AppEnvironment.pagesWithCards`); its ×, a swipe up, or Close (Stays Pinned) in its held menu unloads it and keeps it pinned, and Close All Pins is in that menu. The button at the left is a cloud tabs icon, a stack of tabs with a small cloud (it was a desktop computer, then a panel icon; the iPad's sidebar toggle keeps the sidebar symbol): a tap opens the Spaces panel, a hold lists every Space. The Spaces sheet
  lists the Space's own open tabs under **Today** (as the desktop and the iPad column do), and the search sheet says where a new tab will open (owner, 2026-12-01: a tab made in a Work
  Profile was not under that Space, and the same page signed in to two accounts could not be told apart).
- **Snooze a tab** by holding a Today or pinned card, or its row in Spaces, and choosing **Snooze…**. Pick a reminder and tap a Space or folder. The page is pinned there and hidden from the pinned list until it wakes. Tomorrow is selected when the card opens. A card you snooze in the switcher is still available there, with a moon icon and **Wake Now** in its hold menu.
- **The bar says which Space the page is in** (`BottomBarView.setSpace`, owner, 2026-12-01: reading down a page, nothing said which Space or Profile it was in). A page in a Space
  (not a private tab, not a window with its own sidebar: the iPad's column and the drawer already show it) gives the bar the Space's colours (a soft left-to-right tint of its two theme
  colours), its icon as a 36 pt button that opens the Spaces sheet on that Space, and a small copy of the icon at the left of the host while the bar is collapsed. In the folded
  phone's side rail the button stands above the tabs button. On an iPad or the unfolded Duo the column already shows the Space (the ring round its icon), so its toggle keeps the sidebar
  symbol; with the column away, the bar's sidebar button wears the Space's icon instead (no second button). It is the first control, before the tabs button (the owner chose it over next to the tabs button and against the +). The phone's own Space ("This Phone", "This iPad") is drawn plainly: no icon, no tint.
- **A reinstall starts signed out** (`FreshInstall`). Deleting an iPhone app removes its files but not its Keychain items, so a new install was still signed in to the account (owner,
  2026-12-01). The first launch of an install with no data of its own (no marker in the shared defaults, no `onboardingDone`, no tab model, no sync database) clears the account session
  (and ends it at the service), the phone's sync device key and the key that seals the sync database. An update of an earlier build has its data, so nothing is cleared.
- **From the computer** (`SyncedCapture`, `SnapshotLoader`, `SnapshotTabLoad`, `SnapshotRepair`). A pin or tab of the synced tree may carry `capture` (SPEC 6.9: the
  sealed file's hash and length, its own key, when and how); the sync bridge reads it into `Node.capture` (`remote`: hash, key, vault, `onHub`). The same file keeps
  the copy this phone has, another is a new snapshot, none makes the pin a plain pin again, and the phone never writes it back. "Delete all snapshots"
  (`settings` record `snapshots.deleteBefore`) takes the snapshots taken before it. A copy the phone does not have is fetched when its tab opens: `GET /v2/blob/<hash>`
  through `HubClient.getFile` (a 12 MiB limit for that answer, the bytes checked against the hash, 20 s without a byte is "too slow"), opened with the file's key
  through the core (`SnapshotSeal`, `crescent_file_open`) and **kept sealed** in the store, so the phone can put it back (`SnapshotRepair`: it lists the Hub's files, a
  page at a time, and sends what the computer lacks) and opens it offline. Each way it cannot load is its own view with its action (`SnapshotProblem`; the table is
  section 4 of the plan): offline, cellular only, Local Network off (`LocalNetworkAccess`, from the system's refusal to browse), the computer not found, busy, too slow,
  still arriving, gone, damaged, a newer format, revoked, sync waiting for an update. The tab loads again by itself when the reason goes away (a network change, a
  sync that reached the computer, foreground, and a back-off up to half a minute), never shows a blank page, and keeps the same words after a relaunch.
- **Taking one to the computer** (`SnapshotUploader`, `SnapshotPublishing`). A snapshot the phone takes is sealed with the core's per-file key (`SnapshotSeal`), kept
  sealed, put on the Hub (`PUT /v2/blob/<hash>`) when the computer is reachable, and only then does its pin go out with its `capture` (`TabStore.publishes` includes
  it in the synced tree, the planner's `node.create` carries it, and the core seals that command at reader version 3 by itself). What waits is the snapshot's own
  state, saved with the tab model, so there is no separate outbox: a relaunch resumes it, and deleting the tab before the upload sends nothing. A retry puts the same
  sealed file under the same hash. The order keeps a stop harmless: the sealed file, then the reference (its key is nowhere else), then the model saved, then the page
  dropped. A computer that is away or busy is retried with the sync engine's back-off; a full one (`STORAGE_FULL`) keeps the snapshot on the phone, says so under the
  bar, and is left alone for half an hour; one file the computer will not take does not hold the others behind it. A snapshot sealed for another vault is sealed again
  for this one (the new file waits beside the old until the model naming it is saved); one from another Hub stays the phone's own, and a plain pin if the phone has no copy.
  **It is off in the shipped app** (`SnapshotPublishing.enabled` is `false`): a device that reads reader version 2 stops syncing at the first capture, so no device
  publishes one until the owner says the phones are updated. Turning it on is that one line.
- **Not here yet:** "Download snapshots", the phone's storage limit and Settings › Snapshots.

## The shared sync core (#64, #65)

`Packages/CrescentCore` compiles the sync core in `native/core/sync` (the 18 files of its `sources.txt`, which a test
checks against `Package.swift`) through a symlink `Sources/CCrescentCore/native/core -> native/core` (SwiftPM cannot
reach outside the package). The core's only interface is the C header `crescent_sync.h`, so Swift needs no C++
interoperability. (The day-1 spike that called `native/core/model.cc` through C++ interop has been removed.)

What the host supplies, and where it is:

| The core asks for | Here |
| --- | --- |
| `crescent_crypto` (SHA-256, HMAC, AES-GCM, P-256 sign/verify/ECDH, point validation) | `CryptoProvider` on CryptoKit. The device key is a `P256Identity` (`DeviceKey`: a Secure Enclave `SecKey` that signs and agrees, or a Keychain software key), registered as an opaque handle. |
| `crescent_store` (transactional key-value store) | `SQLiteStore`: one WAL table, `synchronous=FULL`, one owner per database file (a lock file; a second open throws). The vault keys and the Recovery Kit code (`core.keys`, `core.meta`) are AES-GCM sealed with a Keychain key (`KeychainSealer`, this-device-only) by default, so the file alone does not reveal them. **The rest of the core's state is not sealed**: `core.state` and `core.pending` hold the synced tree and queued commands (page addresses and titles), like the app's own snapshot of the same data; they rely on iOS file protection (readable after first unlock) and on being kept out of backups. If the Keychain item is lost (a restore onto a new phone) the store cannot be opened and the phone pairs again. |
| Serialized calls | `SyncCore` is an actor and is opened asynchronously (`SyncCore.open`); the callbacks run off the main thread. One core per store. |
| Transport (SPEC section 10) | Not in the C ABI. `URLSession` in the app (next PR). |

Tests: `swift test` in the package (macOS, fast: crypto known answers, the store, and the protocol vectors) and the app's unit
tests on the Simulator. The vectors that run here, through the C interface on the CryptoKit table: `canonical-json`,
`positions` (the `pos` and `exhausted` cases), `reducer` (all 18 scenarios) and the steps of every `hub` scenario. The
`hub` client flows, and the `envelope`, `hpke`, `membership`, `pairing`, `recovery`, `rebase` and `transport` files use
internal C++ drivers the C interface does not expose; they are covered here only through a desktop-phone round trip
(Recovery Kit, pairing with the check number, HPKE unwrap, bootstrap, commands both ways, an offline queue, revocation) and
by the desktop's own runner. A verify that always succeeds fails the hub steps (negative control).

Two small differences from `crescent_sync.h`'s comments were found and reported: `crescent_canonical_json` answers
`{"ok":true,"canonical":…}` and refuses with `BAD_JSON` (the header says `BAD_REQUEST`).

## Extensions (iOS 18.4+)

- One `WKWebExtensionController` per Profile (`ExtensionManager`), attached to every page of that Profile through its
  `WKWebViewConfiguration`. An extension installed in one Profile cannot see another Profile's tabs or data.
- **Install by Chrome extension ID.** The package is fetched from the Web Store update endpoint, then verified as a
  CRX3: the publisher's RSA/ECDSA proofs must verify over the ZIP, and the key's hash must equal the requested ID. A
  package for another ID, or with altered bytes, is refused whatever route delivered it. The ZIP reader refuses ZIP64,
  encryption, symlinks, paths that escape the folder and oversize archives, and checks every CRC.
- The person approves what the extension asks for before anything is loaded. WebKit does not keep grants, so they are
  stored with the record and re-applied at launch.
- `ExtensionManager.reconcile(profileID:desired:)` is the entry point for the extension IDs and enabled state the
  desktop syncs; it installs what is missing, applies enabled state and removes synced extensions that are gone.
- Compatibility: WebKit's own parse errors plus a short advisory list (`ExtensionCompatibility`) are shown after adding.
  The list is advice, not a gate; it has not been checked against every Chrome extension.
- On iOS 17 the Extensions row explains that extensions need iOS 18.4 and nothing else changes.
- Test tooling: `python3 -I Tools/make-test-crx.py` packs `Tools/test-extension` into a signed CRX (needs `openssl`) for the
  UI test that adds an extension by ID.

## Pairing and sync with the desktop's Hub (#65, #67, #68)

`SyncEngine` (app) and `HubClient` (package) are the phone's half of transport v2 (SPEC 10): signed requests, answers accepted only
when signed by the pinned Hub key, pairing with the check number, the bootstrap, and the pull-then-send loop (`HubClient` is
`native/core/sync/hub_client.cc` in Swift over `URLSession`). The engine opens nothing until the person pairs: no key, no database, no
network. The Hub key, the pairing code's routes and the last working endpoint are kept in the same database as the core's state.

- **Pairing:** only through the Crescent account (owner, 2026-12-02: no QR code, no typed code; see "Sign-in and linking to the computer"
  below). The computer hands the phone a one-time `crescent-pair://` code through the accounts service and approves the phone by itself;
  the phone verifies the approval (MAC, chain, its own record, the Hub's key), unwraps the vault key with its own key and bootstraps. An
  expired or spent code, an unreachable computer and a Hub that asks for a newer app are each shown in words. (An attempt from a code that
  an older version left waiting is still finished: its check number is shown with Cancel.)
- **Syncing:** on foreground, a network change, "Sync now", every 15 seconds while the app is open (`ForegroundPoller`; the desktop never
  calls the phone) and a background refresh. Calls overlap into one; a call made
  during a run asks for one more pass, so a command queued after the run started is not missed. After a failure the quiet triggers wait out a
  back-off. A revoked phone is told so and stops writing; an entry that needs a newer app stops the sync at that entry.
- **App Transport Security:** `NSAllowsLocalNetworking` allows plain HTTP to local and tailnet addresses (SPEC 10.6). Verified from the
  Simulator against a Hub on this computer's LAN address.
- **Not done:** Bonjour discovery is not yet used to find the Hub (the code's `ip` routes are); the Recovery Kit screens; Cloud routes.

Tests: `swift test` in the package runs the real transport against `crescent_dev_hub` on loopback (pairing, both directions, a Hub that
restarts on a new port with queued commands, a Hub that signs with another key, a revoked phone). `ios/Tools/dev-hub-test.sh` runs the app's
own stack on the Simulator against the same Hub on the computer's LAN address, then finds it by Bonjour; it needs the Hub built (cmake, ninja,
OpenSSL 3).

## The synced tree in the tabs and Spaces (#65)

`SyncBridge` keeps the tab model and the Hub's tree in step. It compares trees instead of replaying events, so it needs no log of what the
person did and it repairs itself after a crash:

1. what the tab model has against what the phone and the Hub **last agreed on** (the baseline) is what the person changed. `TreePlanner` turns
   it into commands (create, `setMeta`, `setContent`, `move` with a position key between the neighbours, `trash`), cut by operation count and by
   serialized size (a command is at most 128 KiB), with the actor of whoever made the change (a script or an import is not recorded as the
   person); they enter the core's durable outbox. A change is read against the baseline, never against the Hub's current state, so a stale
   phone never reverts what the desktop did. A rewrite changes only the fields the phone changed, in the group as the Hub has it, so what the
   phone cannot show (a pin's icon, a theme this app does not know) survives;
2. the core's view (the Hub's state plus those pending commands) is made the tab model's state for the synced part
   (`TabStore.applySyncedTree`); this is how the desktop's changes arrive. If the person edited the tabs while a pass waited on the core, the
   view is older than the model: nothing is applied or agreed, and the pass is made again;
3. the result is the new baseline, **saved inside the tab model's own file** (`ModelSnapshot.sync`, a `SyncCheckpoint` with the baseline, the
   id map and the Share commands still to send). The tabs and the agreement are one generation, so a crash can never leave a model that has the
   desktop's pin next to an agreement that has not heard of it (which would read as "the phone deleted it"). The baseline holds only what the
   core has accepted: a command the core refused, or never got, stays a difference to send, never an agreed state. The checkpoint names the core
   database it describes; a different one (disconnect, pair again) starts the agreement over, so nothing is taken for a deletion.

The bridge does nothing until the first bootstrap is in (a phone that has just been approved has an empty view), and it runs after every
successful sync, so what the desktop did shows without another trigger; what it queues is sent without another trigger.

Synced: Profiles, Spaces, folders, pins and Favorites (`fav:<profile>`). The desktop's ids are opaque strings, so `SyncIDMap` gives each a UUID
(the id itself when it is one, else one made from it; never two wire ids on one UUID). **Not synced:** Today tabs, splits (and the pages in
them) and the Archive: the desktop does not publish them, and the phone's Today tabs stay its own. Pages in a split on the phone stay in it and
are not read as deleted; a pin the Hub keeps inside one of the desktop's splits is left where it is. A pin the person unpins is moved to the
Space's Today on the Hub and moved back when pinned again (a pin keeps its identity, SPEC 6.2). A Space the desktop removes stays on the phone
while it has Today tabs, so no open page is lost; a pin made on the phone inside a folder the desktop trashed moves up to what is left and is
sent there.

A pin from the Share sheet is its own command whose id is the pin's id (SPEC 6.6a); the checkpoint remembers that until the core has the
command, so it survives a restart. The old file queue and its flusher are gone; a `sync-queue/` an earlier development build left is read once
(by the commands' own ids) and removed.

First pairing: a phone with only the Profile and Space it was born with (untouched, no pins) becomes the desktop's first Profile and Space, and
keeps its open Today tabs and Archive in them. A phone with pins of its own keeps them and sends them, so the desktop's Profile and the phone's
own sit side by side until the person deletes one.

## Device key, routes, discovery and flush triggers (#67, #68)

Earlier groundwork, built before the wire format existed:

- `DeviceKey`: P-256 key that signs and agrees (the vault key is wrapped to it), in the Secure Enclave when there is one,
  otherwise a software key in the Keychain. Both Keychain items are `AfterFirstUnlockThisDeviceOnly` and not synchronizable, so neither iCloud Keychain nor a
  backup or device transfer carries a phone's identity.
- `RoutePlanner`: same network, then tailnet, then Cloud (pluggable). A route is left only after 3 failures in a row and a
  better one is returned to only after 2 successes and a 10 second stay; opposite results reset the streak, and a
  network change forgets same-network routes until Bonjour finds the Hub again.
- `HubDiscovery`: Bonjour browsing for `_crescent-hub._tcp`, and it reports `denied` when iOS refuses Local Network
  access. The Sync, account and onboarding screens run a Local Network check (`LocalNetworkAccess.check`) while the phone looks for its
  computer, in the foreground, because iOS silently denies the prompt in the background; only a confirmed refusal is shown.
- Flush triggers: foreground and a network change sync at once; a background refresh (`BGAppRefreshTask`,
  `com.crescentbrowser.ios.sync`), the foreground poll (at most 30 s) and a pass the tab bridge asks for respect the back-off (2 s doubling to 5 min), which lives in `SyncEngine`; "Sync now" does not wait.
- Share pins: the Share extension writes `outbox/`; the app pins with the command's id as the pin's id (so a repeat cannot double-pin),
  writes the snapshot, then removes the extension's file; the sync bridge sends the pin (see above).

## Sign-in and linking to the computer

The first launch shows one screen (`OnboardingView`, once: `AppSettings.onboardingDone`; an install from before it existed, with tabs or a
pairing, never sees it) asking the person to **sign in**, with **Not now** (browsing never needs an account, guideline 5.1.1).

The cards before it: Welcome (the Prism moon), Spaces, Pins, and the **sync card** (`SyncTourView`, model `SyncTour`), which shows three toggles with a diagram each, in turn from
the left, a few seconds each, the selected toggle filling like a progress bar and a tap restarting its time (owner, 2026-12-01): **Same Wi‑Fi** (the Hub is the desktop computer; laptop,
phone and tablet each on a line to it), **Your VPN** (the same, the lines dashed as a tunnel; Tailscale is the example) and **Cloud** (the Hub is the cloud, the desktop computer one of four
devices; hosted by us, said without a price or anything to buy). Nothing changes by itself with Reduce Motion or VoiceOver. The moon (`PrismMark`) tilts with the gyroscope
(floats where there is none) and is still only with Reduce Motion, Low Power Mode or in the background: it used to read `scenePhase`, which the UIKit-hosted screens do not keep up to
date, so it never moved (`testTheWelcomeMoonMoves`).

**Sign-in** is the device flow (RFC 8628) the desktop uses, as specified in crescent-cloud's `docs/device-sign-in.md`, with client
`crescent-mobile`: `AccountRules` (origin, bodies, parsing, the polling state machine; the desktop's `cloud_account_policy.h` rules),
`AccountClient` (`URLSession`, ephemeral: no cookies, no `Origin`, no redirects, no cache, 64 KiB bodies), `AccountStore` (the token
and the name and email in one Keychain item per accounts origin, after first unlock, this device only, never synchronized) and
`AccountModel`. The approval page opens in `SFSafariViewController`, where the page offers Apple, Google, Microsoft and a password, and
closes by itself once the phone is approved. Settings › Crescent Account shows the account, Sign Out (this phone's session only) and
**Delete Account** (guideline 5.1.1(v)): `POST /delete-user`; an old session (`SESSION_EXPIRED`) asks to sign in again or for the
password, and an Apple revoke failure deletes nothing.

**Linking to the computer on the same account** (owner decision 2026-11-25: the same account is the same person, and their devices sync by
default; no QR code, no approval click). It is the **only** way a phone pairs (owner, 2026-12-02): there is no pairing screen, QR scanner or
typed code. `AccountLink`: while the phone is signed in, open and not paired, it asks crescent-cloud to be
linked (`POST /api/link`, then `GET /api/link/:id` every 5 s for two minutes, then every 30 s). The computer signed in to the **same
account** (its user ID, never only the email) answers with a one-time pairing code from its Hub; the phone pairs with it exactly as if it
had been given it by hand (SPEC 9), over the same Wi-Fi or the person's tailnet, and the computer approves it by itself and lists the phone. If the
code does not work (another network), the phone asks for a new one. A phone signed in before any computer just waits, browsing with its
own Spaces and tabs; once Crescent Browser is signed in on a computer, the phone links the next time it is open. Nothing runs signed out
or in the background. Once paired, the phone asks to be linked again only to find the computer a moved library went to (below), and pairs
with nothing that way. **Trade-off:** whoever controls the account,
or the accounts service, can add a device to the person's sync. The desktop browser's half is `CloudAccount` linking
(`chromium/crescent/cloud_account.cc`): while a Profile is signed in and phone sync is on, it answers link requests with a one-time code
(`PhoneSync::MintLinkCode`, three minutes, single use) and approves the pairing that arrives on it without the prompt. It answers only
while **exactly one** Profile on that computer is signed in to Crescent Cloud, phone sync is on, no other code is out and the Recovery Kit
has been saved (`cloud_account.cc`, `phone_sync.cc`); otherwise the phone just waits, and its waiting text names these conditions.

**What the screens say** (`SyncStatus`, one pure function drawn by `SyncStatusView` in Settings › Sync with Computer, the account screen
and onboarding; first match wins): connected · signed out of the account whose Hub this phone is on (**Sign In**; the phone keeps its pairing and
its tabs and does not sync) · update needed · removed by the computer ("Your computer signed this phone out. Everything on this phone stays here.
Sign in again to rejoin your computer."; the phone is signed out of the account, and signing in again joins as a new phone) · a Disconnect that
did not finish (**Try Disconnect Again**; nothing pairs meanwhile) · a pairing under way (the link's: "Connecting", no Cancel; or an older
version's: its check number, with Cancel) · signed out (**Sign In**, to the account screen) · Local Network refused (**Open Settings**) ·
retrying with the reason, or the accounts service unreachable (**Try Again**) · waiting for the computer, with what to do there. A paired
phone whose library moved says so ("Your library moved", until it has followed), that it is looking for the new computer, or which computer
it now syncs through.

**One Hub per account (owner, 2026-12-06).** A phone signed in to an account is on that account's Hub and leaves it only by signing out of the
account: there is no Disconnect on it, no Cancel on the link's pairing and no "Connect to your computer" state. Signing out keeps the pairing
(`SyncEngine.hubAccount`, the account's email, kept across launches) and the phone's tabs, Spaces and pins, and stops sync (`isSuspended`);
signing in to the same account carries on with the same pairing, and signing in to another account, or after the computer removed the phone,
forgets the old pairing and joins as a new phone. **Disconnect** stays for a phone paired without an account (an older version's code) that
is not signed in, and for a signed-in phone whose pairing cannot go on: held for a library on Crescent Cloud, or its computer has handed the
library on (`mayDisconnect`). **Disconnect pauses the link** (kept across launches) before the engine forgets the computer so the
phone never joins again by itself as a new device; a new sign-in resumes it, and a signed-in phone an earlier build left paused is resumed at launch.

**Sync by plan.** Free: the same Wi-Fi, or anywhere both devices are on the person's own tailnet (the desktop puts its tailnet address
in the pairing code; the phone tries the same network first, no setting). Paid: Crescent Cloud, the route for syncing from anywhere.
`AccountPlan` reads `user.plan` from the session (`"cloud"`); an answer with no plan the app knows reads as free. The Sync screen and the account screen say which route the last sync used.

**Test end to end:** `node ios/Tools/account-signin-test.mjs --destination 'id=<simulator>'` starts crescent-cloud's Worker locally
(`wrangler dev` from a checkout with `/api/link`, a throwaway D1, no provider credentials, no mail), two local accounts and
`crescent_dev_hub --auto-approve`, plays the computer answering its account's link requests with codes from the Hub, and runs
`AccountUITests`: onboarding skipped and shown once; signing in with the computer's account links and pairs the phone by itself, then
signing out (the computer's sessions are untouched); a new account waits for a computer, then deletes the account (gone from the
service, with its link requests). Development builds take `-accounts-origin https://accounts-dev.crescentbrowser.com` or
`http://127.0.0.1:8790`; release builds use production only. Outside tests a development build remembers the service it was last
launched with, so a phone opened from the Home Screen stays on it; launch once with `-accounts-origin https://accounts.crescentbrowser.com`
to go back to production.

## A library on Crescent Cloud

An account's library can be on Crescent Cloud in place of a computer. The phone then syncs through the service, from anywhere.

- **Where it is.** `CloudJoin` asks the accounts service (`GET /api/hosted-hub`). The account's token goes to that service only, never to the
  sync service.
- **Joining.** The phone shows a short code, and a computer signed in to the account approves it (Settings › Account). The approval is installed
  only with a bootstrap signed by the service key the account named, for this phone and that vault, whose membership chain has not gone back
  (`HubClient.joinHosted`).
- **Syncing.** Every call is signed with the phone's key, and every answer is checked against that one service key (`HostedHub`). While the app
  is on screen a change socket says when there is something new, and the 15-second poll stays quiet unless something waits to be sent, the last
  pass did not finish, or five minutes have passed.
- **What stops it.** A plan that is not active, full storage or a library being moved: changes stay on the phone and are sent later. A removed
  phone: sync stops and everything stays.
- **Nothing is mixed.** A phone paired with a computer keeps that pairing when the account's library is on Crescent Cloud, and follows it only
  by the receipts below. A phone holding one account's library sends none of it to another.
- **Removing it.** Settings › Sync can take a Cloud library off the phone, so that it can hold another account's: the phone signs out of the
  library's own account, keeps its tabs, Spaces and pins, and deletes nothing on Crescent Cloud.
- **Two services.** `accounts-dev` goes with `sync-dev`, and each has its own database, device key and sealing key on the phone.

### Following a library that moved

A library moves between a computer and Crescent Cloud, and the phone goes with it, both ways (`SyncEngine.followIfDue`, `HubClient.follow`).

- **When it looks.** The place it syncs with answers `HUB_MOVED`, is retired (nothing it says can be verified any more) or cannot be
  verified. The phone then asks the accounts service, with the signed-in session, for the published receipts of the library's moves
  (`GET /api/hosted-hub/handover?after=<index>`). Signed out, or signed in to another account, nothing is asked. It backs off from one minute
  to half an hour between tries (Try Again asks at once), and does not open the Cloud change socket for this.
- **What is believed.** Only receipts that verify from the Hub key the phone pinned move the pin (`crescent_core_accept_hosting_move`). When
  the membership chain the phone knows is too short for them, the new place is asked for its chain (`GET /v2/handover`), which proves itself.
- **To a computer.** The phone needs its address: Bonjour on this network, then the account link (the computer answers with a code, and only
  its addresses are read, and only for the pinned key). Only the Hub that signs with the new key is taken. Until one is found the phone waits
  and says it is looking.
- **What is kept.** Everything on the phone. Changes not yet sent stay queued and are sent once, to the new place. The pin moves in one store
  transaction: a stop leaves the phone on the old place or on the new one.
- **Not followed.** A library handed from one computer to another directly (without Crescent Cloud in between): the phone says that the
  library moved and offers Disconnect.

### When a plan ends

`user.planEnd` of the account's session says where a plan stands, and is read at launch and on each return to the app; the last answer is kept
with the account, so a launch without a network knows. `PlanNotice` turns it into the words, as a pure function: a banner at the top of the
Spaces list and of Settings › Sync while a date or a move stands ahead, and, once Cloud sync has ended or the data is deleted, a screen over
the app with **Keep Browsing** (a phone that does not sync still browses), shown once each time the app is opened. A phone that syncs with a
computer again is not told of an ending. The phone never chooses a computer, and the app has no price, purchase or link to buy.

The phone's client against the real sync Worker under local workerd, with the native driver as the computer: joining, a lapsed plan, a
retired vault, and following real moves to a computer and to Crescent Cloud (no hosted resource is used):

```sh
(cd packages/cloud/worker && npm ci)          # from the repository root
cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_hosted_replica
CRESCENT_HOSTED_REPLICA=$PWD/build/sync/crescent_hosted_replica node --test packages/cloud/worker/phone-interop.test.mjs
```

## What the owner needs to do (cannot be done from code)

- Apple Developer team, App Store Connect record, bundle ids above (or choose others), TestFlight group.
- Request the default-browser entitlement `com.apple.developer.web-browser`; until it is granted the
  `http`/`https` URL schemes and the entitlement are deliberately absent from `Info.plist`.
- Export-compliance answers for encryption (`ITSAppUsesNonExemptEncryption`) before TestFlight.
- For each submission: the App Review notes, the demo account and the App Privacy label in [`docs/app-review.md`](docs/app-review.md).
- A physical iPhone connected and trusted for the Secure Enclave, Local Network and background-refresh checks.

## Known limits of this build

- iOS 17 and 18.x runtimes could not be installed (Xcode 27.2 only downloads the current runtime), so
  behaviour on iOS 17 is checked at compile time (deployment target 17.0, `#available` gates) only.
- Sync is real (core, transport, pairing, Hub client, the tree in the tabs). Not done: the Recovery Kit screens, Bonjour-found routes in
  the sync path, Today tabs and splits on the wire (the desktop does not publish them), and a position-key reindex test against a Hub. Nothing
  has run on a physical iPhone.
- Extensions: tested with a generated test extension on the iOS 27.2 Simulator, not with real Web Store extensions. App
  Review's reading of guideline 2.5.2 for downloaded extension code is untested; Kagi's Orion is the precedent.

## Pages that do not load

WebKit shows nothing for a page whose first load fails, and `reload()` on it does nothing. `TabSession` records the failure
(`TabSession.failure`: the address, WebKit's reason, and whether the network is to blame), the tab shows `LoadFailureView` ("Can't open
this page", Try Again), and `reload()` / `retryFailedLoad()` load the address again. A cancelled navigation, or one WebKit handed to a
download or a policy decision, is not a failure. Choosing a tab that failed loads it again; when the network comes back the pages a window
shows that failed for that reason load again by themselves (`BrowserViewController.networkRestored`).
