# Plan: the phone pairs only through the Crescent account (no QR code, no typed code)

Status: **implemented in this PR** (plan revised after an independent review, Astra, 2026-12-02). Owner direction (2026-12-02): "why are we still using qr code
scan to pair. we should remove that feature soon. all future testing should go by account-based syncing via real account ID in
crescent-cloud deployed to dev env."

## What is there today (main at 6a8abb5)

The phone has two ways into the same SPEC 9 pairing (`SyncEngine.startPairing(code:)` with a `crescent-pair://v2?d=…` code):

1. **Manual** (`ios/CrescentMobile/Sync/PairingFlow.swift`): Settings › Sync with desktop › "Pair with desktop" opens `PairingView`:
   a Bonjour list of Hubs, a camera QR scanner (`QRScannerView`), a text field for the code (the computer offers **Copy Code** beside the
   QR picture; it does not print the code), then the check number while the person approves on the computer.
2. **Same account** (`ios/CrescentMobile/Account/AccountLink.swift`, owner decision 2026-11-25): signed in, open and not paired, the phone
   asks crescent-cloud to be linked (`POST /api/link`, then polls `GET /api/link/:id`); Crescent Browser signed in to the same account
   with phone sync on answers with a one-time code from its Hub (`PhoneSync::MintLinkCode`); the phone pairs with it and the computer
   approves without asking. `LinkStatusView` (onboarding) shows its state.

## The computer's conditions for answering (verified in code; they decide whether the phone ever links)

The computer answers a link request only when **all** of these hold, and otherwise the phone just sees no answer:

- exactly **one** Profile on that computer is signed in to Crescent Cloud, and it is the one answering (`cloud_account.cc:575-600`; it
  counts saved session files too, and it checks again before approving, `phone_sync.cc:1756`). With two signed-in Profiles the computer
  says "Use Show Pairing Code in Phone sync instead", which is exactly the path this plan removes;
- Phone sync is on, no manual code is out, no other link attempt is under way, and the **Recovery Kit has been saved**
  (`phone_sync.cc:1854-1866`).

**Consequence:** the phone change is safe to build and merge, but must not ship to testers or the store until the computer gives the
multi-Profile person a way to link (the desktop builder's decision; the interim instruction is "sign out of Crescent Cloud in the other
Profiles on that computer; no Profile is deleted"). The phone's waiting text names these conditions.

## What changes on the phone

### Removed

- `PairingView`, `PairingModel`, `QRScannerView`, `PairingInvite` (scanner, typed code, the Bonjour list), `AVFoundation` in the app.
- `-uitest-pairing-code` / `UITestHooks.pairingCode` (Debug and its Release stub). The direct engine tests (`DevHubSimulatorTests`,
  the package's `DevHubIntegrationTests`) and the Bonjour tests stay; `dev-hub-test.sh` loses its UI step only.
- Copy that sends the person to scan or ask for a code: the Sync footer, the engine's pairing error texts (`SyncEngine.swift:~299`),
  `AccountLink`'s and the onboarding's doc comments.

### Kept

- The protocol, `startPairing(code:)`, the core's check number, revocation, the vault. A phone already paired stays paired.
- `AccountLink`'s ownership flag (persisted), its re-check after the asynchronous answer, and sign-out cancelling only an unfinished
  attempt it owns: an attempt from an older build can still be restored after the update.
- `URLResolver`'s protection against sending a pasted `crescent-pair://` text to search.
- `NSLocalNetworkUsageDescription`, `NSBonjourServices`, the Bonjour fallback, and `NSCameraUsageDescription` (web pages' camera through
  WebKit), reworded to "Crescent uses the camera for sites you allow."

### One status, shown in Sync, Account and onboarding

A pure function `SyncStatus.make(engine state, signed in, link status, link paused, local network, cleanup failed)` → title, detail and
actions, unit-tested over every combination and drawn by one view. Precedence, first match wins:

| Condition | Shown | Actions |
|---|---|---|
| Paired (signed in, signed out, or another account) | "Connected to your computer" + route, last sync | Sync now, Save a backup file, Disconnect (as today). Signing in to another account never moves the vault. |
| `.needsUpdate` | "Update Crescent to keep syncing" | none needed to sign in; Disconnect |
| `.revoked` | "Your computer removed this phone" | **Reconnect as a new phone** (explained: the computer lists a new phone; signed out → Sign In first), Disconnect |
| Disconnect left something behind | the error, linking paused | **Retry disconnect** |
| `.pairing`, manual attempt restored from an older build | the check number and "Your computer shows the same number. Approve this phone there." | Cancel pairing |
| `.pairing`, the link's attempt | "Connecting to your computer…" | Cancel (pauses linking until **Connect to your computer**) |
| Unpaired, signed out | "Sign in to Crescent to connect this phone to your computer. You can browse without signing in." | **Sign In** (the account flow from Settings › Crescent Account, with its waiting and cancel states) |
| Unpaired, signed in, linking paused (after Disconnect or Cancel) | "This phone isn't connected." | **Connect to your computer** |
| Unpaired, signed in, Local Network denied | "Turn on Local Network for Crescent so your phone can reach your computer." | Open Settings (re-checked on return) |
| Unpaired, signed in, retrying | the reason (accounts service unreachable vs computer unreachable) | Try again (same loop, never a second one) |
| Unpaired, signed in, waiting | "Waiting for your computer. On your computer, open Crescent Browser, sign in as ‹email›, turn on Phone sync and save your Recovery Kit. Only one Profile there can be signed in to Crescent." | Try again |

Notes:

- **Disconnect does not relink by itself.** It sets "linking paused" (persisted); only **Connect to your computer**, **Reconnect as a
  new phone** or a new sign-in (the person asking to connect) clears it. `disconnect()` sets `.unpaired` before it can return `false` (`SyncEngine.swift:586`), so a failed cleanup sets
  the pause too and foreground delivery (`AppEnvironment.swift:584`) must not start the link while it is set.
- **Local Network:** `AccountLink` tries the code's addresses first and Bonjour only as a fallback, and a pass can succeed over a tailnet
  without ever asking. The Sync screen runs the existing foreground permission check (`HubDiscovery`) while it is open and the phone is
  unpaired, and only a **confirmed** denial shows the warning (unknown is not denied).
- `LinkStatusView` today says "Looking" for `.idle` and "Synced" for any paired vault; it is replaced by the shared view.
- The screen title becomes "Sync with your computer"; app text says computer, never Mac.

## Tests

| Test | A mutation that must make it fail |
|---|---|
| `SyncStatus` unit tests over engine state × signed in × link status × paused × permission × cleanup | put signed-out before paired; map `.needsUpdate` to waiting; treat unknown permission as denied; let a failed disconnect relink |
| `AccountLink`: paused is respected on start/foreground; Connect clears it; Cancel of its own attempt pauses; failed POST and repeated poll failures surface a reason; an answer that arrives after sign-out (or sign-in to another account) starts nothing | ignore the pause; drop the reason; let a late answer pair |
| Relaunch with a restored manual attempt shows the number and Cancel; with the link's attempt shows Connecting; sign-out cancels only the link's | hide the number; cancel every attempt on sign-out |
| UI: Settings › Sync, signed out: Sign In opens the sign-in sheet; no scanner, no code field; queue count still shown | unhook the Sign In action |
| UI (account rig, `account-signin-test.mjs`): sign in → links and pairs by itself; Disconnect → stays disconnected until Connect | auto-relink after Disconnect |

Removed: `testPairWithATypedCodeAgainstTheDevHub`, `testSyncScreenShowsTheQueueAndOpensPairing` (replaced above), the runner's initial
code in `account-signin-test.mjs`, `dev-hub-test.sh` step 3.

## Testing against the dev environment

- iPhone Simulator, **freshly erased** (the sync database and device key are not per accounts origin, so an old pairing would pass
  without testing anything), Debug build with `-accounts-origin https://accounts-dev.crescentbrowser.com`.
- The computer's build launched with `--crescent-accounts-origin=https://accounts-dev.crescentbrowser.com` and a scratch
  `--user-data-dir`. Both sides silently fall back to **production** on a bad value: check each Account page shows the dev service before
  signing in.
- **One** dev test account from the owner (through a secret request, never chat), one answering computer and one phone reserved for the
  run; only one Profile on that computer signed in; Recovery Kit saved on the computer first.
- What dev sees: real sign-in sessions and device authorizations, and link requests carrying the phone's name, platform and a one-time
  code (Hub key, vault ID, addresses). Pairing changes the test vault's members. Nothing is deployed. Receipts keep out credentials,
  tokens, codes, Recovery Kits and identifying screenshots; at the end, sign out normally and remove the test phone on the computer.
  Account deletion is tested only on the local rig's throwaway accounts.
- The real computer must also be checked for: the multi-Profile refusal, the unsaved Kit, and a pin made on each side arriving on the
  other (a "Synced" label alone proves nothing).
- The real iPhone (later, on the owner's word): a development build; the first Local Network prompt, denial, return from Settings, and a
  tailnet-only pass.

## Documents

`ios/README.md` (both sync sections), `docs/privacy.md` (it says self-hosted sync works the same without an account: now it needs a free
account; a paired phone keeps syncing after sign-out), `ios/docs/app-review.md` (the waiting state; browsing and deletion need no
computer), `ios/docs/device-test-plan.md` rows A1–A3 and A10 (dated results kept as history), `ios/Tools/device-rig/README.md`.

## Not in this PR (the computer, for the desktop builder)

- **Done on the computer (2026-12-07):** Settings › Phone sync no longer shows the QR code, Copy Code or the pairing-code button
  (`PhoneSyncQrView` is removed from `settings_view.cc`); the card says "To add a phone, sign in to Crescent on it with this account…".
  `PhoneSync::NewPairingCode`, `phone_sync_model.h` `MakeQr` and the Hub's code commands stay in the sync code (the smokes and the
  dev Hub use them) but nothing in Settings calls them. The approve/deny prompt for a request is kept; it can only appear for a
  manual code, so it is not reachable from Settings now.
- **Blocking for release:** the multi-Profile refusal's text points to the pairing code. The computer needs a supported link route for a
  person with more than one signed-in Profile, or at least new text ("sign out of Crescent Cloud in the other Profiles"). The new text
  is in (`cloud_account.cc`, `phone_sync.cc`: "Sign out of Crescent Cloud in the other Profiles (none is deleted), then try again on the
  phone."); a real link route for several signed-in Profiles is still not built.
