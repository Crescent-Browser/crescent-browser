# Plan: updating the ad, tracker and cookie-banner lists between app releases

Status: **specified 2026-11-28; the manifest tool, the shared test vectors and a C++ verifier were written 2026-11-30 (see "Built" below). No channel, download or install exists. Not for 1.0.** Decided by an Opus 5.5 review on the owner's delegation (2026-11-28). Nothing is hosted and no deployment is authorized, so 1.0 ships its lists inside the app and phones and computers contact nothing. This document is the format both platforms will follow when a channel is built after launch, so the desktop agent and the iPhone side build compatible halves. See `ios/docs/content-blocking.md` and `docs/plans/content-blocking-desktop.md`.

## Decisions
1. **No channel in 1.0.** There is no host; the release key is offline and signs only notarized builds (`docs/releases.md`); a list key, a signing pipeline and a host would all be new work days before 2026-12-01. EasyList's `! Expires: 4 days` tells subscribers how often to fetch; it does not mean the rules stop working. A rule that breaks a site stays broken until the next release; the per-site switch softens that.
2. **Transport, later: static files on our own host** (`updates.crescentbrowser.com/lists/v1/<format>/`, the host `docs/plans/updater.md` recommends). Each device fetches its own files. Delivering lists from the computer to phones through the Hub would need a small protocol amendment (the clean-up rule "delete the files nothing names", `SPEC.md:218`, only knows captures) and would leave out phone-only use; it stays a fallback. Crescent Cloud would only re-serve the same files, and list updates must never need an account.
3. **A separate manifest, a separate key** (below). The app-update key never signs lists.
4. **No design change for App Store rule 2.5.2:** a content-rule list is declarative data that WebKit compiles, not downloaded code. No script is ever downloaded. *(The computer, 2026-12-23: replaced for the blocking pack, a separate extension with scripts; `blocking-pack.md`. The phone is unchanged.)*
5. **The cookie list is named `cookie-banners`** (owner, 2026-11-30: what Arc calls it, on both platforms; Arc's release notes say "cookie banners"). The phone already ships this name. `banners` is not a name.
6. **A list may live at any secure address** (owner, 2026-11-30): any `https` URL of the update manifest's shape, not held to our host or path.
7. **The manifest bundled in an app is not checked** (owner, 2026-11-30): the app's own code signature protects it. Only downloaded manifests are verified and expire.

## The manifest
One per list format: `wkcontentrulelist-1` (iPhone) or `chromium-dnr-1` (computer). The envelope is the release manifest's (`docs/releases.md`).

```json
{"manifest":{"schemaVersion":1,"type":"crescent-filter-lists","format":"wkcontentrulelist-1",
 "sequence":17,"issuedAt":"2026-12-08T00:00:00Z","expiresAt":"2027-01-07T00:00:00Z","minAppVersion":"1.0.0",
 "lists":[{"name":"ads","url":"https://updates.crescentbrowser.com/lists/v1/wkcontentrulelist-1/17/ads.json",
  "size":1843200,"sha256":"<64 hex>","ruleCount":48211,
  "sources":[{"name":"EasyList","licence":"CC-BY-SA-4.0","url":"https://easylist.to/"}]}]},
 "signatures":[{"keyId":"crescent-lists-1","signature":"<88-char base64>"}]}
```

- `sequence` is an integer that strictly increases per format. Validity is at most 45 days. `name` is one of `ads`, `trackers`, `cookie-banners`; one to eight lists. Strings follow the release manifest's ASCII rule and the 64 KiB envelope limit applies. Numbers are read as in `docs/releases.md`.
- **Signed bytes:** pure Ed25519 over the RFC 8785 (JCS) serialization of `manifest`, as in `docs/releases.md`. Keys are written in a fixed order, so neither side needs a general JCS library.
- `url`, a list's and a source's, is any `https` address of the release manifest's `url` rule (decision 6).
- `sources` feeds the Licences screen and `THIRD_PARTY_NOTICES.md`.
- **Order of the field checks**, so that every verifier names the same fault: the envelope (its members, then each signature's members, key id and signature), then the manifest: **the members of every object before any value**. The manifest's members come first, then each list's, followed at once by its sources', list by list. In one object an unknown member is reported before a missing one.
- **Computer:** static rules cannot change between releases, so an updated desktop list must fit dynamic rules, at most 30,000 (the bundled lists already use them: 14,870 rules for the three lists in 1.0, with 1,000 kept for the per-site rules).

## Keys
A separate pinned key file, `release/filter-list-signing-keys.json`, with the same shape and the same rotation and retirement rules as the release keys. The owner creates the list key on the release Mac following `docs/signing.md` (nothing here creates or reads a key). The private half becomes a secret in a GitHub Actions environment, `filter-lists`, and the owner approves each run; a second "next" key stays offline. Risk: a CI secret is weaker than an offline key; someone holding it could block or hide sites but could not run code.

## What a device checks, in order
For a downloaded manifest:

envelope, signature, `type` and `format`, time (not yet valid, expired), `sequence` greater than the current one, each file's size and SHA-256, the list must compile, and only then an atomic swap. Failure codes: the release codes plus `wrong-format`, `rollback`, `compile-failed` and `stale`. A bad signature, rollback, mismatch or compile failure discards the new list and keeps the current one. **An expired manifest is a soft failure:** keep the last good list and say "lists not updated since …". **Never fall back to no list.**

## Bundled against downloaded
The app ships the same manifest for its bundled lists. It is not verified and does not expire, because the app's code signature protects it (decision 7); the app reads its `format` and `sequence`. The list in use is the one with the higher `sequence`; a tie goes to the bundled one. A downloaded list whose `minAppVersion` is above the app's version is ignored. After an app update a downloaded list older than the new bundle is deleted. (Today's iPhone code lets any override that compiles beat the bundled list; that is replaced.)

## Privacy
A plain GET: no cookies, no cache, no conditional headers (an `If-None-Match` would reveal the installed version), no identifier, a fixed User-Agent `Crescent-Lists/1` with no app or OS version. The host learns the IP address, the time and the platform (the `format` in the path). About once every 24 hours plus a random 0-6 hours, only while the app is in use; list files are fetched only when their hashes change. A Settings switch, "Update blocking lists automatically", is on whenever blocking is on; with it off the app contacts nothing. The host keeps no request logs, or at most 7 days, with no analytics. Apple counts data as collected only if it is kept longer than needed to answer the request, so a label of "Data Not Collected" stays true under either reading of the App Privacy label (`docs/identifiers.md` around line 196); both points are unverified until the host's logging is confirmed. Policy text: "Crescent checks once a day for new blocking lists. The request carries no identifier; our host sees your IP address only to answer it and keeps no logs."

## Test vectors both sides must pass
`tests/fixtures/filter-list-manifest-vectors.json`, signed with throwaway keys and never pinned: a valid manifest and the same manifest reformatted; a tampered manifest; an unpinned key; a retired key only; rotation; expired, not yet valid, and the clock-skew edge; an equal and a lower `sequence`; wrong `format` and wrong `type`; a `minAppVersion` above the app; size and SHA-256 mismatches; an unknown field; a duplicate field; a list count of 0 and 9; a tie with the bundled list; a bundled list newer than the download.

## Who does what
- **Desktop agent:** `filter_list_manifest.py` beside `update_manifest.py`, with the vector generator and the vectors; a C++ verifier (BoringSSL `ED25519_verify`) that passes them; how updates reach `declarativeNetRequest` dynamic rules; measure the request with `tools/chromium-network-observe.mjs`. After launch: the conversion and signing workflow and the hosting.
- **iPhone:** a `FilterListManifest` verifier (CryptoKit `Curve25519.Signing.PublicKey.isValidSignature`) and canonical writer; an installer that stages files in the App Group, checks size and hash, compiles, swaps atomically and keeps the last good list; the sequence rule above; a bundled manifest; tests against the shared vectors. No fetcher in 1.0, and the Settings switch only once a channel exists.

## Built (2026-11-30)
- `tools/release/filter_list_manifest.py` (`create`, `sign`, `verify`; the envelope, canonical bytes and Ed25519 code are `update_manifest.py`'s). It refuses to pin the app-update key or a test key in the list key file. `tests/filter_list_manifest_test.py` tests it and runs in CI.
- `tests/fixtures/filter-list-manifest-vectors.json`: manifest cases and selection cases, described in its `comment`. Its keys were made for the file, their private halves were never written anywhere, and every id begins `test-only-`. `python3 -B tests/filter_list_manifest_test.py --write-vectors` writes it again with new keys; otherwise the file is the same.
- `native/core/filter_list`: the C++ verifier and the selection rule, standard library only, with Ed25519 supplied by the host (`ed25519_openssl.cc`: OpenSSL 3, or BoringSSL's `ED25519_verify`). Its key loader refuses the same public keys as the tool, from `refused_keys.h`, which `--write-vectors` (or `--write-refused-keys`, after the app-update keys change) writes and a test holds to the key files. CMake builds it and, where OpenSSL 3 is found (not on Windows), runs it against the vectors. It is not part of the Chromium or iOS builds.
- Built for the computer (2026-12-02): the lists shipped in the app are converted to format `chromium-dnr-1` by `tools/filter_lists_dnr.py` (the bundled `lists-manifest.json` has `format` and `sequence`, 1) and are installed by the built-in extension's service worker as the extension's **dynamic** rules, replaced whole when the data version changes (`docs/implementation-status.md`, "Blocking ads, trackers and cookie banners"). A downloaded list after launch takes the same path: the service worker replaces the three ranges of rule ids, which is what "replace whole" means here, and the 30,000 ceiling is the converter's check.
- Not built: the key file and key, fetching, staging, compiling and the atomic swap, the Settings switch, and the measurement of the request.

## Places this plan left open
Each choice below was made to build the vectors and awaits the owner. Vector cases that depend on one are marked `"basis": "open"`.

| Open point | Chosen |
| --- | --- |
| Code for a wrong `type` | `wrong-target` |
| Code and place of a `minAppVersion` above the app | `wrong-target`, checked after `type` and `format`, before time. A stored download like that is ignored |
| `stale` | Named by the plan without a condition: nothing answers it. `compile-failed` is the installer's |
| App versions | `minAppVersion` is `MAJOR.MINOR.PATCH`; an app version is 1 to 4 numbers of at most nine digits, compared numerically, a missing one being 0 ("1.0" is 1.0.0); an unreadable one satisfies nothing |
| `sequence` | 1 to 2^53−1; a device gives the sequence of the lists it uses (0 for none) |
| Lists | Names may repeat (eight lists, three names), each entry with its own file; equal URLs are not refused |
| `size`, `ruleCount` | 1 to 2^31−1. No size limit from the 12 MiB blob limit, no rule limit for `wkcontentrulelist-1`, and `ruleCount` is not compared with the file |
| The 30,000 limit | All `chromium-dnr-1` lists of a download together, a field rule (`invalid-field`) |
| `sources` | At least one, `name` and `licence` not empty, no maximum |
| Files | Judged by size and SHA-256 per URL; a missing file is `size-mismatch`; without files, the manifest alone is judged |
| Time | The update manifest's rules: 300 s of clock skew for "not yet valid" only |
| The bundled manifest's file | The manifest object alone, as strict JSON; only `format` and `sequence` are read |
| Bundled against downloaded | Only an older download is deleted (a tie is kept, unused); one that is older and needs a newer app is deleted; expiry plays no part; a download of another format is ignored and kept |
| Nesting | A value more than 64 containers deep is `malformed` |
| Tool defaults | 30 days of validity |

The phone's bundled `manifest.json` today has another shape, with no `format` or `sequence`.

## Not verified
Review turnaround, how fast lists go stale, how AdGuard and 1Blocker update theirs, converted list sizes against the 12 MiB blob limit (`SPEC.md`), the host's logging.
