# The blocking pack: ad blocking on the computer that updates itself

Status (2026-12-25): **on.** The pack's id and the key of its descriptions are pinned (`chromium/crescent/blocking_pack.h`), so the first release that has them installs it. The downloads are in [crescent-blocking-pack](https://github.com/Crescent-Browser/crescent-blocking-pack).

## Why
The blocker in the app has three lists, frozen at each release, and cannot run the small page scripts that stop video ads. Measured on real pages (about 1,500 home pages and 1,000 sites' inner pages, one city, signed out), today's blocker left ads on noticeably more sites than uBlock Origin, uBlock Origin Lite or Brave's engine, which could not be told apart; and those three showed no ads on the YouTube videos tried, where today's blocker did. Of the three, uBlock Origin Lite needs the least from this browser: it is an ordinary Manifest V3 extension with rules, so no request, frame or script hook has to be kept working in Chromium at every rebase.

## What it is
A **separate program under the GPL-3.0**: a modified copy of uBlock Origin Lite with a small bridge, in its own repository, published as a signed CRX file. This repository stays MIT and holds none of it: not its code, rules, scripts or lists. The app does not contain it either. The browser downloads it as its own file, runs it as an extension, and the two exchange one stored value (below).

## How it is installed
Chromium's external-extension route, at the location Chromium has for built-in parts it downloads (`kExternalComponent`): installed silently, enabled, not on the extensions page, one copy unpacked in each Profile. `chromium/patches/0013-blocking-pack.patch` is all it needs:

| Change | Why |
| --- | --- |
| One provider in `external_provider_impl.cc` | Names the CRX file and its version. Chromium checks the signature against the pinned id, refuses older versions, and indexes the rules |
| The id is skipped in `extension_updater.cc` | That location is auto-updated and an extension without an update address asks the Web Store, which would tell Google the id and version |
| The id is skipped in `toolbar_actions_model.cc` | The shield is the control. The pack keeps its `action`: its worker uses it, and Chromium's blocked-request count expects one |

The component loader was not used: it does not index static rules, and extensions loaded that way may run scripts where others may not (the Web Store, other extensions' pages). The provider answers from disk alone at every start, because Chromium uninstalls an extension its provider stops naming.

One file, `pack.json`, says which pack is in use and under which sequence, and is replaced whole. **Every Profile moves to the pack it names**, newer, older or none, whenever that Profile is open (`blocking_pack_loader.cc`): Chromium installs a newer version by itself, and for an older one the newer is uninstalled first. A Profile that was closed when a bad pack was taken back is put right when it opens.

## What the browser and the pack say to each other
The browser writes `crescentBlocking` into the extension's `chrome.storage.local`, the same value the blocker in the app gets:

`{v: 1, adsAndTrackers: bool, cookieBanners: bool, sitesOff: [host, …], session: string, seq: integer}`

The pack applies it and, only when its rules and scripts have changed, writes `crescentBlockingAck: {session, seq}`. `adsAndTrackers: false` means block nothing, in pages that are already open too. A host in `sitesOff` means that host and its `www.` form and nothing else, as in the blocker in the app: not the hosts under it, which may be other people's (`gov.uk` is the key of `www.gov.uk`). The pack ignores `cookieBanners`: hiding cookie banners stays with the blocker in the app.

## Which of the two blocks (`blocking_handover.h`)
One at a time. The pack is in charge once it has acknowledged a write that tells it to block; the blocker in the app then keeps only cookie banners. Switching ad blocking off takes it out of charge at once. At a start the last state is believed, so an ordinary start does not install and remove 15,000 rules: for 20 seconds for the pack to be there, then for up to two minutes for its worker to answer, because a busy computer can take that long and its rules are already at work. After its first answer it has 20 seconds for each change. One that does not answer is switched off first and then the blocker in the app takes over: it could be blocking with no way for the person to stop it. The next start enables it again, and so does a later check, at most every three hours: browsers stay open for weeks. A pack that is removed leaves the blocker in the app in charge at once; ads can show for the few seconds its rules take to install. The blocker in the app has to acknowledge too, and is told again if it does not. A page reloads after a change only when every blocker concerned has acknowledged it. Only an extension that came by the route above is told anything or believed.

## The manifest and updates (`blocking_pack_service.cc`, `native/core/blocking_pack`)
A minute after the start and every 4 to 6 hours, while ad blocking is on, the browser reads a small signed file from the pack repository's newest GitHub release, and downloads the pack only when the file names another one, or when the copy here is missing or damaged. It does nothing in a browser started with `--disable-background-networking`, as automated tests are, unless that names a test server. When the network or the disk was not there it tries again after 2, 10 and 30 minutes: a computer that has just started or woken often has no network yet.

`{"payload": "<base64 of the manifest>", "signatures": [{"keyId", "signature"}]}`, and the manifest: `type` ("crescent-blocking-pack"), `schemaVersion` (1), `sequence`, `packId`, `minAppVersion` and `pack`: `{"version", "url", "size", "sha256"}`, or `null`.

- Ed25519 over the manifest's bytes exactly as published. Checked in order: envelope, signature, fields, pack id, `sequence` not below the last one carried out, app version. Then the file: size, SHA-256, the CRX's own signature and id, and the version inside it, all before it takes the place of the pack in use.
- The manifest names the one pack to use. **Taking a pack back** is naming the last good one under a higher sequence; `null` means use no pack, and the blocker in the app does the work; it holds for every browser, whatever `minAppVersion` says, because one that is too old for today's packs may have the one that is to be taken back. A version keeps its contents for good: a corrected pack gets a version of its own, the tool that writes manifests checks that against every one published before, and a browser refuses other contents under the version it has.
- Nothing expires. A failed fetch, a refused manifest or a wrong file changes nothing. A computer that can no longer reach GitHub keeps its last pack, whose lists are still newer than those in the app.
- A browser refuses a field it does not know. A later format needs another file name beside this one, and this one has to stay.
- Settings > Privacy names the version of the lists while the pack is in charge, so that a person who writes in can say which they have.
- The requests carry no cookie, identifier or installed version. They start only at that repository's releases and may be redirected only to GitHub's file hosts. Switching ad blocking off drops a request that is on its way.
- `tools/release/blocking_pack_manifest.py` writes a manifest; `tests/fixtures/blocking-pack-manifest-vectors.json` holds the cases both sides pass.

## Two keys, in two places
Whoever can publish a pack can run code in every page, so one leaked secret must not be enough. The CRX is signed by the job that builds it. The manifest is signed by a second job, elsewhere, which rebuilds the pack from the same recorded inputs, compares it, runs the checks (known ad addresses blocked, well-known sites and sign-in pages not) and only then signs. Every release keeps its inputs, and the same inputs give the same file, on Linux and on a Mac. The second job writes its descriptions into a repository of their own, without secrets: with write access to the downloads it could change the workflow there and have the first key.

What this does not cover: a computer that is signed in to GitHub as the owner and also has the second key. It could change the browser itself just as well.

## What is for good
The address of the downloads repository, the pack's id, and the description key and its name are in every browser that has shipped. The organisation and that repository can never be renamed, moved or made private. There is no second address and no spare key, on purpose: when a key or the address is lost, a new version of the app with other ones is the way out (its updater does not need the pack), and until then every browser keeps the pack it has. The other repositories (the source, the signed descriptions) are not known to the browser and may change.

## Not solved
YouTube makes blocked viewers wait a few seconds before a video starts, with every blocker tried. Ads stitched into live streams (Twitch) are not removed. The pack follows one project, and Chromium's rule interface sets its limits. Its page scripts go by the address of each frame, not of the page: with a site off, they still run in frames of other sites inside it, and not in its own frames inside other sites. Requests that a site's own worker makes stay blocked with the site off. Guest windows have not been given the pack.
