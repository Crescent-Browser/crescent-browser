# Signing and Apple credentials

How Crescent's apps are signed, which private key lives on which computer, and how to set up another computer. The
identifiers (bundle IDs, App Groups) are in [`identifiers.md`](identifiers.md); how a release is built and verified is in
[`releases.md`](releases.md). **No private key, password or API key belongs in this repository, in a chat, in a log or in a
screenshot.** This page names them and says where they are kept, never what they contain.

## The account

One Apple Developer Program membership, **Individual**, team ID **`RKS6P2346W`**, enrolled 2026-11-24, renewed every year.
Every Apple identity for Crescent, and for any later app that shares the membership, hangs off this one team. The team ID is
public (it is inside every signed app); everything below it that is private is listed in the table.

Some computers also hold identities of **other teams** (for example a company's Developer ID). A tool that is told only
"use the Developer ID certificate" can pick the wrong one. **Always give the full identity and the team:**

```
Developer ID Application: Minyu Gao (RKS6P2346W)        --team-id RKS6P2346W
```

## What is where

| Need | Credential | Kept on | Notes |
| --- | --- | --- | --- |
| iOS development builds | Apple Development certificate, made by Xcode | each Mac that builds for a device | Never copied between Macs. Xcode signed in to the account holder's Apple ID. |
| iOS TestFlight and App Store | Apple Distribution signing, cloud-managed by Apple | no computer holds the private key | Released from GitHub (`release-ios.yml`, [iOS releases](releases.md#ios-releases)) with an App Store Connect API key (Admin role, `crescent-ios-release`), kept only as `ios-release` environment secrets. Uploading from Xcode's Organizer on a signed-in computer still works. |
| macOS DMG (outside the Mac App Store) | **Developer ID Application** certificate (issued 2026-11-24, expires **2027-12-24**) and its private key | the **release Mac** only, in its own keychain `crescent-release` | Only the account holder can create the certificate. Back up an encrypted `.p12` in the owner's password manager. |
| Notarization | App Store Connect API team key `crescent-notary` (Developer role), saved as the `notarytool` profile `crescent-notary` | the release Mac, in the login keychain | The `.p8` can be downloaded once: keep it in the password manager, not in a repo. Revoke and replace it if it is ever exposed. |
| Update manifests | Ed25519 key `crescent-update-key` | the release Mac, outside any repository | Only the public key is committed: [`release/update-signing-keys.json`](../release/update-signing-keys.json). Back up the private key. |
| Sign in with Apple for Crescent Cloud | Services ID, key and email sources (see `identifiers.md`) | the Crescent Cloud machine | Not a signing key. |

The release Mac is the always-on Mac mini. The other computer builds, tests and uploads to TestFlight, and holds no
Developer ID key.

## Set up a Mac for development (any Mac)

1. Xcode, then Settings, Apple Accounts, **+**, Apple ID: sign in as the account holder. Check that the team is listed.
2. In the repo, write the team into the uncommitted per-developer file (git ignores it):
   `printf 'DEVELOPMENT_TEAM = RKS6P2346W\n' > ios/Config/Local.xcconfig`. Each checkout or worktree needs its own copy.
3. Use **Automatically manage signing** with team `RKS6P2346W` for the app and the Share extension. Never pick another team
   or a "Personal Team".

## Set up the release Mac

Done once on 2026-11-24. To redo it on another Mac, use this order, and do the password steps yourself, never through an agent:

1. Create a dedicated keychain, so Crescent's key is apart from every other identity: `security create-keychain` with a
   new password, `security set-keychain-settings -lut 28800`, and add it to the search list. The login keychain stays the default.
2. Make the signing request **inside** that keychain: `openssl req -new -newkey rsa:2048 -nodes` (subject
   `CN=Crescent Developer ID`), then `security import` the generated key into the dedicated keychain and delete the key file.
   The request file holds only a public key and can be moved freely.
3. In the developer portal, Certificates, Developer ID Application (Developer ID G2), upload the request, and download the
   `.cer`. Import it into the dedicated keychain. `security find-identity -v -p codesigning <keychain>` must list
   exactly the identity above.
4. Run `security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k <password> <keychain>` so `codesign` can use the
   key without a prompt. It needs the keychain password.
5. Notarization: in App Store Connect, Users and Access, Integrations, App Store Connect API, create a team key with the Developer
   role, then `xcrun notarytool store-credentials crescent-notary --key <.p8> --key-id <id> --issuer <uuid>`. Check with
   `xcrun notarytool history --keychain-profile crescent-notary`. (An Apple ID with an app-specific password also works.)
6. Update key: `python3 tools/release/update_manifest.py keygen --output <path outside the repo>.pem --key-id <id>` prints
   the public entry. Commit only that entry, and with it the result of
   `python3 -B tests/filter_list_manifest_test.py --write-refused-keys` (the filter-list verifier's list of the keys it
   refuses, which holds every update key; a test fails until it matches).
7. Back up the `.p12`, the `.p8` and the `.pem` in a password manager, then delete the loose copies.

Verified on 2026-11-24: the identity is valid, `codesign --force --timestamp --options runtime` signs a throwaway file with
the chain ending in Apple Root CA, no prompt appears, and `notarytool` accepts the saved credentials. **Not yet exercised:**
signing and notarizing a real Crescent app, signing a disk image with it, and stapling. `docs/releases.md` lists the release tools' open items; expect small
fixes on the first real run.

## Development and QA apps: no keychain password after each build

The browser keeps its Safe Storage key (cookies, saved logins) in the login keychain. When a build first reads it,
macOS asks "Crescent Browser wants to use your confidential information stored in "... Safe Storage"", and Always
Allow remembers the app by its **designated requirement**. An ad-hoc signature's requirement is that one build's code
hash, so every new build is a stranger and asks for the login password again. Signed with the team's certificate, the
requirement names the bundle ID and the team instead, so every later build signed the same way is let in without asking.

On the release Mac, package development and QA apps with the team identity:

```
python3 tools/package-macos-dev.py --qa --output 'build/qa/Crescent QA <date>.app' \
  --identity "Developer ID Application: Minyu Gao (RKS6P2346W)" --team-id RKS6P2346W
python3 tools/install-qa-app.py 'build/qa/Crescent QA <date>.app'
```

- The first team-signed build asks **once** more (Always Allow); later ones don't. Changing back to ad hoc, to another
  identity or to another bundle ID asks again.
- Before copying anything the packager checks that exactly one keychain holds that identity, that its certificate
  belongs to `--team-id` (another team's identity is refused even if named), and that its keychain is **unlocked**. A
  locked `crescent-release` stops it with the unlock command; it never prompts and never takes the password. Unlock it
  yourself (`security unlock-keychain ~/Library/Keychains/crescent-release.keychain-db`); it locks again after 8 idle hours
  or sleep. After signing it checks every bundle's signer and the app's requirement, and records both in the receipt.
- Development signatures have no secure timestamp and no hardened runtime, and are never notarized: they are for this
  Mac, not for distribution.
- `tools/install-qa-app.py` refuses an ad-hoc QA build unless `--allow-adhoc` is passed (expect the password prompt then),
  and any other signature that is not team `RKS6P2346W`'s. It verifies a copy of the new build (with that team requirement)
  beside the installed one and replaces the installed app only when the copy passed.
- A Mac without the Developer ID key (the other computer) packages ad hoc, as before.

Release builds are already signed with the Developer ID (below), so an update keeps the keychain access of the build
before it. `tools/release/verify.py` now also requires the app's requirement to name `com.crescentbrowser.macos` and the
team, not a code hash. The check reads the requirement's top-level clauses (comments removed) and accepts only codesign's
own form: `anchor apple generic`, the bundle ID, certificate fields that exist and the team (or, for a development
certificate, the signer's own certificate name); an `or` at the top level or any other clause is refused. Checks: `python3 -B tests/stable_signature_test.py`.

`install-qa-app.py --retire` moves older QA **bundles** under `~/Applications/Crescent*/` to the Trash, each by itself (the same whole-bundle test as for the app it replaces, below): never a folder, never what else is in the folder (an owner's note, a release app, any other bundle), never a linked folder or bundle. It unregisters from Launch Services only stale QA and development copies (`com.crescentbrowser.macos.<something>`, or one still under the retired `org.crescent.browser.` prefix); the production browser (`com.crescentbrowser.macos`) and any registration that does not say which app it is are never unregistered.

The installer deletes the app it replaces, so it replaces only a real Crescent QA app: a real folder with a real `Contents` folder
(no symbolic link at the top of the bundle or directly in `Contents`), an `Info.plist` naming `com.crescentbrowser.macos.qa[.<run>]`
and the executable that plist names. A file, a link, another app (the release browser included), or a plist with nothing behind it at
the install path stays, and the script stops before it copies anything. It is checked again on the occupant after it has been moved
aside (it can change while the new build is copied and verified): a mismatch puts it back untouched, before Launch Services or any
older bundle is touched. The new build is put in place with an exclusive rename (`renamex_np` with `RENAME_EXCL` on macOS), so a folder that appears at the install path meanwhile is not replaced: the script stops with the old app and the new build kept in the staging folder. `tests/install_qa_app_test.py` runs all of this with `HOME` in a temporary folder, never the real
`~/Applications`.

## Signing a release

On the release Mac, with `crescent-release` unlocked (`security unlock-keychain ~/Library/Keychains/crescent-release.keychain-db`):

```
tools/release/build_release.py --work-dir <dir> --version <V> --build <N> --arch <arm64|x64|universal> \
  (--previous-manifest <the last release's update manifest> | --first-release) \
  --identity "Developer ID Application: Minyu Gao (RKS6P2346W)" --team-id RKS6P2346W --keychain-profile crescent-notary \
  --update-key-id crescent-update-key --update-private-key <path>.pem --update-keys release/update-signing-keys.json \
  --source-commit <sha> --build-args <args.gn> --build-record <build.json> --app-archive <crescent-macos-arm64-app.tar> --execute
```

`--build` must be above the last release's build: give the last release's update manifest (`--previous-manifest`, fetched with `tools/release/previous_manifest.py`) or, for the target's first release only, `--first-release`; a manifest or stage step without one is refused. `--arch` is `arm64`, `x64` or `universal` (the release workflow builds `arm64`).

The order is: sign the app, make the DMG, **code-sign the DMG** with the same identity and a secure timestamp (Apple asks for a signed
image before it is notarized), then notarize the signed DMG, staple it, sign the update manifest and stage. The DMG is signed by the
same pinned code as the app (`sign_apply.sign_image`), so it can only be `Developer ID Application: Minyu Gao (RKS6P2346W)` with team
`RKS6P2346W`; an ad hoc run signs no image. No extra secret is needed: the identity is the one already in the keychain.

Give the app as the build job's archive and nothing else: the builder verifies the archive against the build record, extracts
the app from it into the work directory (an extraction already there is kept only when the work directory's record vouches for it, otherwise it is made again), and signs a clone of that extracted app only. (`--app` is for a local test copy
with no archive; given beside an archive it must be the very same tree, or the run is refused before anything is signed.)

Set the repository variable `MACOS_TEAM_ID` to `RKS6P2346W` (public, already set). A pinned update key that is retired stays retired: a retired key stays retired and is never removed or marked active again (`tools/release/key_history.py`, run on every pull request; docs/releases.md, key rotation). The release verifier checks the team,
the authority chain and the notarization ticket.

## Signing on a GitHub-hosted runner (release workflow)

`release.yml` can sign the macOS release on a GitHub-hosted runner (see [`releases.md`](releases.md#release-builds-on-github-hosted-runners)).
It needs copies of three keys in the `browser-release` environment's secrets: the Developer ID `.p12` and its password, the
`crescent-notary` API key (`.p8`, key ID, issuer ID) and the update key `.pem`. **Adding them is the owner's decision**, made
in the repository settings, never through an agent; until then they stay only on the release Mac as above, and a release
stops at the macOS signing job. Limit the environment to `desktop-v*` tags (the first release was made under `browser-v*`; see docs/releases.md), so a signing job
runs only from a release tag, which only a repository admin can make. It has no required reviewers since 2026-12-20 (docs/releases.md, "No approval click").

On the runner the job makes a temporary keychain with a random password, imports the `.p12` into it, and refuses to sign
unless that keychain holds exactly `Developer ID Application: Minyu Gao (RKS6P2346W)` (`tools/release/ci_build.py
check-identity`). `build_release.py` then signs the app and the DMG with that identity and `--team-id RKS6P2346W`. The keychain, the `.p8` and the
`.pem` are deleted when the job ends, also when it fails. Test builds run on their own are not re-signed (left as the linker signed them) and use no secret.

## The key that is not on GitHub

The build signs the update manifest with a key from the `browser-release` environment. A second key, which only the owner holds,
can be made a condition: pinned with `"status": "required"`, a browser built with it trusts no update without that signature,
whoever else signed (`native/core/update/manifest.cc`, `Read`). Then the release workflow alone cannot update anybody; the
owner's signature on the draft does. Browsers from before it ignore the extra signature and go on updating.

**Setting it up, once.** On a computer that does not build releases and is not signed in to GitHub, with the key on a USB stick
that is kept somewhere else, and a second stick as the backup (without this key those browsers can never be updated again):

```
python3 tools/release/update_manifest.py keygen --key-id crescent-owner-key --output /Volumes/<stick>/crescent-owner-key.pem
```

It prints the public half. Add that entry to `release/update-signing-keys.json` with `"status": "required"`, run
`python3 -B tools/update_pinned_keys_header.py --write`, and merge both files before the tag of the release that should start it.
The rule holds for every update *after* that release.

**At every release after it.** The run makes its draft and says that the owner's signature is missing. On the owner's computer:

```
gh release download desktop-v<V> --dir draft                       # or download the files in the browser
python3 tools/release/cosign.py draft --private-key /Volumes/<stick>/crescent-owner-key.pem
gh release upload desktop-v<V> draft/*.update.json draft/SHA256SUMS.txt --clobber   # or in the browser
```

`cosign.py` signs only a manifest the build signed, beside the very installer it names. Look at that installer first: this
signature is what lets it onto people's computers. Then publish the draft. Forgotten, nothing breaks: browsers refuse the update
until it is there.

## Dates to remember

- Developer ID Application certificate expires **2027-12-24**: create the next one in advance, sign with it, and keep both
  until the first has expired.
- The membership renews yearly (enrolled 2026-11-24). If it lapses, apps stay installed but signing, TestFlight and updates stop.
- Pin a **second** update key (`docs/releases.md`: normally two, the current and the next), so a key can be rotated without
  stranding installed browsers. Make it the owner's key below.

## Rules for agents and scripts

- Never print, `cat`, log, commit, paste or screenshot a private key, `.p8`, `.p12`, `.pem` or a password. Compare hashes instead.
- Never run a signing or notarization command that does not name the full identity or profile above.
- Do not create, delete or reset keychains. Do not touch identities of other teams.
- Do not give an agent the keychain password. Unlock the keychain yourself, then start the agent.
- Another app on this membership gets its own bundle ID from a domain its owner controls (not `com.crescentbrowser.*`), and
  its own App Group names. The store page shows the account holder's name until the membership becomes an Organization.
