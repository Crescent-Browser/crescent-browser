# Onboarding: Crescent Cloud choice, checkout and the Recovery Kit

Status: the page and the native side are built, including hosted sync itself on macOS. The native code has been type-checked against
the Chromium 160 headers and the browser-free parts are tested (native core, policy smokes, the preview harness, an interop run against the
sync Worker under local workerd), but **it has not been built into the app or run there yet**, and no real payment or hosted account has
been used. The page is `chromium/crescent/onboarding/welcome.{html,js,css}`; the native side is `chromium/crescent/onboarding_ui.cc`,
`cloud_account.cc` and the hosted replica (`native/core/sync/desktop_replica.cc`, `chromium/crescent/sync_replica_service.cc`).

## Native now, and what is left

Since 2026-12-18 (third round) Welcome has no set-up checklist for the default browser, notifications and Local Network: the default
browser is a switch on the Privacy step, notifications are left to Chromium's own ask when a site wants them, and nothing asks for Local
Network access. The natives for those (`localNetworkStatus`, `openLocalNetworkSettings`, `setNotifications`, the 7-day trial) are still
built and are described below, but **Welcome sends none of them**; it never sends `{mode: 'trial'}` either.

Built:

- `getState` reports `localNetworkStatusAvailable` (true on macOS), `defaultBrowserTrialAvailable` (true on macOS for a regular
  Profile) and `cloudCheckoutAvailable` (true on macOS when the accounts origin is the production or the development one, which
  each have their own sync service; false for a local accounts server and in the manual Hub-joining QA mode).
- `cloudEntitlement` reads `GET /api/auth/get-session` (`user.hostedAccess` alone decides `active`; `preview` counts on the
  development service only) and `GET /api/billing` (plan, and `pending` while a subscription is incomplete), both with the app's
  session. Device and storage limits are `packages/cloud/plans.mjs`'s. A failure is `{error: 'offline' | 'failed'}`. No event is
  pushed; the page polls.
- `openCloudCheckout` checks the plan and interval against fixed lists and asks the accounts service for the signed-in account's payment
  page (`POST /api/computers/checkout`, with the app's session and installation key). It opens only an address on
  `https://checkout.stripe.com`, in a small Crescent window (a Quick Window of the Welcome Profile), so nobody signs in a second time to
  pay and the default browser is not involved. The service answers a page only to a computer's own session; an email-and-password sign-in
  could not set up the vault, so it is answered `{error: 'computerSession'}`, nothing opens, and Welcome offers to sign out.
- Stripe returns to `<accounts origin>/checkout-complete` or `/checkout-cancelled`. The window then closes, Welcome comes to the front, and
  the page hears `cloudCheckoutEnded` ('paid', 'cancelled', or 'closed' when the person closed the window). That event only changes what
  the page says: `cloudEntitlement` alone decides that a plan is active. If the person moved the page into a main window ("Open in
  <Space>"), that window is not closed. Pressing the same plan again brings an open payment window forward; another plan replaces it.
- An account that already has a plan which is not active (its payment failed, or it has just started) is answered `{error: 'subscribed'}`.
  Welcome then offers "Open account page", which sends `{manage: true}` and opens the accounts site in the default browser.
- The Cloud choice is its own setup state: the Profile pref `crescent.cloud_hosted` holds the account id that chose it, written
  before anything else, so a relaunch or a reopened Welcome goes on with it. `MayImportHere` allows import for that account.
  `accountSetup` takes `cloud`, `confirmHostedKit`, `copyKit`, `saveKit`, `downloadKit` and `showKit`, and answers `cloudKit`, `cloudReady`,
  `cloudWaiting`, `cloudError`, `cloudMoved`, `connected` or `hubOffline`, with `hosted`, `hostedFounder`, `hostedRequestCode`,
  `hostedProblem` and `personalHub`.
- The first computer makes the vault and must save its Recovery Kit before sync counts as set up. Another computer of the account
  shows its code and waits for approval in Settings > Account on a computer already syncing.
- An account with a Personal Hub is not sent to pay: the Cloud cards say "To move your Personal Hub here, open Settings › Account on your Hub" and have no button.
- `localNetworkStatus` probes with Network.framework: it browses for Crescent's own Bonjour service (`_crescent-hub._tcp`, already
  in the app's `NSBonjourServices`) off the main thread. A browser that becomes ready is `allowed`; DNS service error
  `kDNSServiceErr_PolicyDenied` (-65570, also -65555) is `denied`; no answer in 3 seconds, or a failure, is `unknown`. The first
  probe is what makes macOS ask, so the page only sends it after "Allow access". It could not be tested yet that macOS 15 and 26
  report denial through the browser's state handler rather than only through results; if it does not, `denied` never appears and
  the page's row stays on its "not sure" wording.
- `openLocalNetworkSettings` opens `x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork`.
- `setDefaultBrowser` takes `{mode, days}`; no argument is `always`. `trial` looks up the current default http handler
  (`NSWorkspace`, on a thread that may block), writes `{previous bundle id, started, ends}` to Local State
  (`crescent.default_browser_trial`, registered with the content-blocking Local State prefs so no `browser_prefs.cc` change is
  needed), then asks macOS. `always` clears any record. If the person says no to macOS, the record is cleared when the request ends.
  If Crescent is already the default there is nothing to go back to, so no record is written.
- `getDefaultBrowser` and `default-browser-changed` report `{state, daysLeft}`. The existing state name for "not the default" is
  kept (`not-default`, what the page already reads); a running trial is `trial` with `daysLeft` rounded up.
- When the trial is over and Crescent is still the default, the first browser window of a launch gets an infobar-style bar,
  "Keep Crescent as your default browser?", with Keep and "Switch back to <previous browser name>". Keep clears the record. Switch
  back asks macOS to give http and https to the previous browser and clears the record; if macOS refuses, or the previous browser is
  gone or never known, the button reads "Open Desktop & Dock settings" and opens that pane. Closing the bar leaves the record, so it
  asks again next launch. A record is dropped quietly when Crescent is no longer the default at launch.
- Making Crescent the default from Chromium's own Settings during a trial does not end the trial: the record stays and the bar asks "Keep?" when
  the trial is over. Ending it would need a hook in Chromium's settings handler (a patch plus a build dependency) for a harmless extra question, so it
  is left.
- The Local Network probe treats a browser that is `ready` as tentative: `allowed` after 1 second without a denial, or at once when a browse result
  arrives; a denial in between wins (`LocalNetworkProbeDecision` in `default_browser_trial_policy.h`). The bar has its own infobar identifier, added by patch 0012.
- Test switch `--crescent-default-browser-trial-seconds=N` (1 to 86400) shortens the trial to N seconds. It is honored only when the
  bundle id is not the release app's `com.crescentbrowser.macos`; the release app ignores it.
- The rules are in `chromium/crescent/default_browser_trial_policy.h` (standard library only) and tested by
  `default_browser_trial_smoke` (`tools/build-chromium.py --target default_browser_trial_smoke`; it also compiles with a plain C++20
  compiler). The system calls are in `default_browser_trial_mac.mm`; the bar and the glue in `default_browser_trial.cc`.
- `chromium/patches/0012-onboarding-native.patch`: the friend slot the desktop infobar gate requires, the one startup call, two deps.

Not built:

- Moving a library between a Personal Hub and Crescent Cloud, in either direction. If the service says the library is somewhere
  else than this Mac knows, the Mac stops syncing, keeps its changes and says so.
- Email-and-password sign-in cannot set up Crescent Cloud (or a Personal Hub): the accounts service gives it no computer session.
  The message asks to sign in with Apple, Google or Microsoft.
- A native bar for the other platforms: the trial is macOS only.

## What the page does

### Step 9, How will you use Crescent?

Page 2 (owner decision, 2026-12-18). It replaces "Where should your Hub live?"; the two ways it offers do not use the word "Hub". An account that already has a
library never sees it: the lookup answers a client state and the Mac goes on to join (step 11).

- **Just this Mac**: "Everything stays on this computer. You can add devices later in Settings." One click continues (the `local` action,
  then Import: there is no checklist step any more).
- **On several devices — sync pages and pins**: "Keep your Spaces, pins and Today tabs the same on your Mac, iPhone and other computers." Choosing it opens,
  under it, a native `<input type="range">` labelled "How many devices? (computers, tablets and phones)" from 2 to 7 (7 reads "7 or more devices", and the picture on the right says the same: no plan changes past it; the value is
  also the `<output>` text and the range's `aria-valuetext`; the default is 2). Under the slider are the plan cards that fit that
  number, **side by side, tall, in three columns**, each with one button that continues at once; pressing anywhere on a card presses its button. Opening the option
  scrolls it to the top of the page's scroll area (`scrollIntoView({block: 'start'})`, smooth unless the person prefers reduced motion; never
  past it), so the slider and the cards are in view without scrolling.

| Devices | Cards |
| --- | --- |
| 2 | Self-host (free), Cloud, Cloud Plus |
| 3 to 6 | Self-host (free), Cloud Plus |
| 7 or more | Self-host (free) only, with the line "Crescent Cloud plans cover up to 6 devices." |

  The page names the choices "Self-host (free)", "Cloud" and "Cloud Plus" (`CHOICE_NAMES`). "Crescent Cloud" and "Crescent Cloud Plus"
  remain the products' own names: checkout, the accounts site, Settings and the status lines that talk about the service keep them.
  A plan is shown while the number is no more than its `devices`; the devices, storage, prices and the launch offer all come from
  `CLOUD_PRICING` (the page's one data object), so a new plan appears by being added there.
  - **Self-host (free)**: "This Mac keeps your devices in sync. Keep Crescent open on this Mac; your devices sync on the same Wi-Fi or through a
    personal VPN." Button "Continue free": the `claim` path (Hub start, then the Recovery Kit). Always shown. When an earlier Hub is
    still on this Mac the card says that continuing reconnects that same Hub to the account (paired phones stay; a saved kit is not
    asked for again). When this Mac holds the Hub setup already (see below) the card goes back to its Recovery Kit step: no new claim.
  - **Cloud** and **Cloud Plus**: "Up to 2 devices · 1 GB" and "Up to 6 devices · 25 GB", the monthly price (Cloud Plus
    shows the regular price struck through and "Launch offer · 30% off"). Button "See plan →" signs in if needed, opens
    checkout for that plan and goes on by itself (step 15). The same states as before: "<plan> is active on your account" with
    "Continue with Cloud →" and, for an account that has a Personal Hub, "To move your Personal Hub here, open Settings ›
    Account on your Hub" with no button. **There is no "Coming soon" anywhere.** While `cloudCheckoutAvailable` is false (the accounts
    server has no hosted sync) the Cloud cards stay, their button disabled, with the plain note "This accounts server doesn’t offer Crescent
    Cloud." (the managed-account line says the same thing; the checkout step's note too).
- The right half is one picture that follows the choice, with no carousel and no tabs: one computer for "Just this Mac"; for several
  devices that many device icons (at most six drawn, the last a "+") around this Mac, or, while a Cloud card is hovered or
  focused, around a cloud. Hovering or focusing a choice previews it; reduced motion stops the packets.
- "Use another Mac as my Hub" is gone, and so is the page for waiting for it (old step 12, "Set up your other Mac"). A Mac whose
  account later has no Hub (the Hub on the other Mac was undone while this Mac was joining) comes back to this page, which says so.
- An account that has no Hub yet but whose Mac cannot host one (another account's connection here, or leftover sync data) is answered
  here too, now that page 1 has no way on without the account: only "Just this Mac", with the reason, Check again (where waiting can
  change it) and Sign out. "Just this Mac" after such a refusal goes through Import like any other.
- An email-and-password sign-in cannot make a Hub: only a computer's own session (the Apple, Google or Microsoft device sign-in) can, and the
  accounts service refuses `POST /api/hub-setup` with 403 `computer_session_required` (or `installation_required`) otherwise.
  `CloudAccount::OnSetupResponse` answers that as its own setup state, `computerSession` (decided by `ComputerSessionAnswer`, which
  also reads the checkout route's refusal), and not as `unavailable`: it changes nothing it learned about the account, so Just this Mac
  still works, and it is never retried by itself. Continue free (or a lookup) is then answered on this page, in place of the plan cards:
  "This sign-in can’t set up sync on this Mac yet. Sign out, then sign in with Apple, Google or Microsoft — or choose Just this Mac." with
  "Just this Mac" and "Sign out of this account", one click each, and no Check again, slider or plan cards. The Cloud checkout (step 15)
  says the same thing in its own words when it is refused for the same reason.
- **This Mac holding the Hub reservation** (it was claimed here, or Back came from the Recovery Kit) shows page 2 as usual, with the
  Self-host card continuing to the Recovery Kit (step 10) without claiming again. "Just this Mac" gives the reservation back first and
  then goes on as Just this Mac, to Import (the `release` action, then `local`). If the Hub cannot be given back safely (it already
  runs and is paired), "Just this Mac" is disabled with a note, and only the Self-host card goes on. An earlier Hub on this Mac keeps its
  notice, "Retire the old Hub and connect" and "Use just this Mac".
- Page 2 has no Back: a signed-in person has nothing to go back to on the account step.

Import comes right after the sync choice is settled: after "Just this Mac", after the Hub's Recovery Kit, after the Cloud step. A Mac that
joined an account's existing library is the exception and goes from "Your Hub is here." to Appearance (native refuses importing there,
`MayImportHere`).

### Step 10, the Recovery Kit

Title "Choose how your other devices sync securely." Only the Personal Hub (Self-host) route has it. It has one button for the file and
none to copy the kit:

- **Download Recovery Kit** sends `accountSetup('downloadKit')`. Native writes the kit **without a Save panel** into the browser's
  download folder (`DownloadRecoveryKitFile` in `phone_sync.cc`; the pure name rule is `recovery_kit_name.h`): "Crescent Recovery Kit.txt",
  or "Crescent Recovery Kit (2).txt", "(3)" ... when a file of that name is there (the name is reserved by creating it exclusively, so
  two windows never share one), mode 0600, written to a temporary name and renamed (atomic). The reply is the setup state
  `kitDownloaded` (the Hub setup is still held and the kit still unconfirmed, like `recoveryKit`) with `kitFile` (the name) and
  `kitFolder` (the folder's own name, never a path); a failure is `kitFileError`. The page then says
  "Saved to Downloads › Crescent Recovery Kit.txt" (the folder name is native's `kitFolder`; "Downloads" when it sends none) with
  "Show in Finder" (`accountSetup('showKit')`: native reveals only the file this window wrote, never a path the page names). The
  download does not confirm anything: whether this Mac may give the Hub back is decided by the confirmation only.
- **Continue** downloads the kit first if none was written yet, then confirms it (`confirmKit`) and goes on to Import. The kit is
  never confirmed unless a file was written: a failed download shows the problem, stays on this step and sends no `confirmKit`.
  A kit that was written but whose confirmation failed stays on this step, and the next Continue only confirms.
- **I changed my mind — just use this Mac (no sync)** (`#kit-undo`; also `#hub-undo` on the Hub choices) is one click: it gives the Hub setup back
  (`release`) and goes on as Just this Mac to Import (`local`). It stays until Continue has confirmed the kit. If the release fails, it says so
  and keeps the button; a release that is still pending offers "Try again". (It was "Undo Hub setup" and "Retry undo".)
- **Back** goes to step 9 ("How will you use Crescent?"), never to the page that says "This Mac hosts your Hub".

### Step 15, Crescent Cloud checkout

One press of a Cloud card's button does all of this: if the person is signed out, go to the account step and come back; read the
subscription; if there is none, open checkout; wait; when the subscription turns active, go straight on to the Cloud step (16), whose
first row is "Save your Recovery Kit". There is no "Payment received" page (owner decision, 2026-12-16).

| State | Shows | Way out |
| --- | --- | --- |
| checking | spinner | none |
| signIn | "Crescent Cloud needs an account." (only when the page was not started from the card) | "Sign in or create an account" goes to step 1; after sign-in the page returns here with the plan kept and checkout opens |
| ready, gate on | plan summary (only when checkout was opened before and is offered again) | "Continue to payment" |
| ready, gate off | the same, with "This accounts server doesn’t offer Crescent Cloud." | the button is disabled |
| opening, waiting | "Finish paying in the checkout window." and a spinner; "Confirming your payment…" once that window says paid; "Checkout isn’t finished." with no spinner when it was closed or cancelled | "Open checkout again" and "I prefer free self-hosting" side by side, "Choose another option" below; Escape does nothing |
| active | nothing: the Cloud step shows at once | none |
| error: offline, openFailed | what went wrong | "Try again", "Choose another option" |
| error: subscribed | "This account already has a plan." | "Open account page", "Choose another option" |
| error: account | "This account needs attention first." (signed in, but `changed`, `conflict` or `rejoinFailed`) | "Try again", "Choose another option" |

Rules that came out of review:

- "I prefer free self-hosting" goes back to step 9 with "On several devices" open and the Self-host card's "Continue free" in focus. A payment that went
  through all the same is not lost: step 9 reads the subscription again and the Cloud cards say "... is active on your account".
- "Try again" after an error reads the subscription first and opens checkout again only when there is no payment.
- Leaving a payment (Escape, Back) is blocked while opening or waiting. "Choose another option" is allowed; when step 9
  is shown again after a checkout was opened, the page reads the subscription again and, if it is active, the Cloud cards say so
  ("... is active on your account", "Continue with Cloud →").
- Polling: one request at a time (a tick is skipped while one is in flight, each read gives up after 10 s), every 3 s for the first
  90 s and every 10 s after, three failures in a row show "You're offline" (and "Try again" reads the subscription before opening
  checkout again).
- After paying, the right side no longer says "Paid, from ...". The caption is built from `CLOUD_PRICING`, and the summary's
  features come from `CLOUD_PRICING.features`. The summary names the plan as "Cloud" or "Cloud Plus".

### Step 16, the Cloud step

Step 16 used to be a checklist ("Set up Crescent to work best") for the default browser, notifications, Local Network and open at login on
every route. It is now **only the Crescent Cloud route's**: "Just this Mac" and the Personal Hub go from their choice straight to Import,
and a Mac that joins an account's existing library still goes to Appearance. It keeps its title and its footer (Back, Continue; the
sticky footer keeps "Continue anyway" off the bottom edge at 950 x 560). Its rows, in this order:

| Row | Shown | Needed |
| --- | --- | --- |
| Save your Recovery Kit | while the library is being made or its kit is not saved (and `cloudCheckoutAvailable`) | yes: sync is not set up until it is saved |
| Your Hub in the cloud ("Included") | once the kit is saved | no |
| Open at login | always | no |

- The kit row shows its progress while the vault is made ("Try again" after a failure, with a short reason), then "Save…" (the native Save
  panel, `saveKit`) and "Copy", then "I've saved it", which sends `confirmHostedKit`. (The Cloud route's kit row was not part of the Hub
  Recovery Kit step's change to one Download button.) Losing every device without the kit loses the library.
- Open at login is a switch (`role="switch"`), on and off. It shows a status and "Open Login Items settings" instead while macOS still has to
  approve it, and "Not available" where it cannot be offered.
- The lede lists the Needed rows that are shown, or says nothing is needed. Continuing with a Needed row off is allowed: the first press shows
  "Without these, ..." in place of the lede and the button becomes "Continue anyway".
- The right half is a showcase that follows the hovered or focused row: the Hub in the cloud that keeps syncing while the Mac is off; why only
  the person's devices can read the library; the Hub awake and tabs waiting at login. Each is SVG with gentle CSS motion and stands still
  under `prefers-reduced-motion`.
- There are no default-browser, notifications or Local Network rows, and no trial. (Their natives still exist; see the top.)

#### The default browser, on the Privacy step

The Privacy step (7) has, **at the top**, the switch "Make Crescent your default browser", **on by default**. Nothing happens when it is
flipped. **Finish** applies it: when the switch is on and Crescent is not already the default, Finish sends `setDefaultBrowser` once (no
argument, meaning "always"), before the "all set" overlay; macOS may then show its own confirmation. When the switch is off, or Crescent
is already the default (the switch is then disabled and says so), or the browser does not offer it (`getDefaultBrowser` answers
`offer: false`, `waiting`, or an `unknown` state), nothing is sent, and the row is hidden when the page cannot tell. Native
`setDefaultBrowser` also skips `MakeDefault()` when Crescent is already the default. Notifications are not touched: Chromium's own
permission ask stays as it is.

## The gate

Everything that talks to Crescent Cloud is behind `getState`'s `cloudCheckoutAvailable` (default false, also false when the key is
missing). While it is false the page sends **no** `cloudEntitlement` or `openCloudCheckout`. The native side turns it on only when
this browser can actually use hosted sync, so nobody is asked to pay for something the app cannot use. While it is false the Cloud cards
are still drawn, with their button disabled and the note "This accounts server doesn’t offer Crescent Cloud." (no "Coming soon").
`localNetworkStatusAvailable` and `defaultBrowserTrialAvailable` are still reported, but Welcome no longer reads them.

Why the gates matter, verified in Chromium 160: a `chrome.send` name that the WebUI never registered reaches
`DUMP_WILL_BE_NOTREACHED` in the browser process (`content/browser/webui/web_ui_impl.cc`, `ProcessWebUIMessage`). In a
non-official dev or QA build that is fatal (the browser process crashes). In an official build it is only reported, and the page's
promise for that message never resolves. So a page must not send a name the browser does not have.

## Native messages

All use the page's usual `chrome.send(name, [callbackId, ...args])` and answer through the callback id.

| Message | Arguments | Reply |
| --- | --- | --- |
| `getState` (existing) | none | adds `cloudCheckoutAvailable` (read by Welcome), `localNetworkStatusAvailable` and `defaultBrowserTrialAvailable` (all bool; the last two are no longer read) |
| `cloudEntitlement` | none | `{state: 'none' \| 'pending' \| 'active', plan: 'cloud' \| 'cloud-plus', devices: number, storageBytes: number}` or `{error: string}`. `plan`, `devices` and `storageBytes` are read only when `state` is `active`. `pending` means a checkout is being processed. A `lapsed` account billing state (`packages/cloud/plans.mjs`) is `none` here. |
| `cloudEntitlement` (event) | pushed with `webUIListenerCallback('cloudEntitlement', reply)` | the same shape; optional, the page polls anyway |
| `openCloudCheckout` | `{plan: 'cloud' \| 'cloud-plus', interval: 'month' \| 'year'}`, or `{manage: true}` | `{opened: true}` once Stripe's page for that plan shows in its own window (`manage`: once the account page was opened in the default browser), or `{error: 'offline' \| 'failed' \| 'computerSession' \| 'subscribed'}` |
| `cloudCheckoutEnded` (event) | pushed with `webUIListenerCallback('cloudCheckoutEnded', how)` | `'paid'`, `'cancelled'` or `'closed'`: the payment window is gone. It never says that a plan is active |
| `localNetworkStatus` | none | **Not sent by Welcome any more.** `{state: 'allowed' \| 'denied' \| 'unknown'}`. `unknown` means macOS has not asked yet. Probing is what makes macOS show its prompt the first time. |
| `openLocalNetworkSettings` | none | **Not sent by Welcome any more.** Nothing; opens System Settings, Privacy & Security, Local Network |
| `setDefaultBrowser` | none (Welcome's Finish sends this only), or `{mode: 'always'}`, or `{mode: 'trial', days: 7}` (not sent by Welcome any more) | the existing default-browser info; `{state: 'trial', daysLeft}` while a trial runs. With nothing to change (Crescent is already the default) native does not ask macOS again. |
| `accountSetup` `downloadKit` | none | `{state: 'kitDownloaded', kitFile, kitFolder}` after the kit was written to the browser's download folder without a panel, or `{state: 'kitFileError'}`; the Hub setup stays held and the kit unconfirmed |
| `accountSetup` `showKit` | none | `{state: 'kitDownloaded', ...}`; reveals the file this window wrote in Finder, never a path the page names |

The page also reuses `accountSetup` with `lookup` to learn whether the person is signed in, `release` (the Hub setup given back),
`local` (Just this Mac), `confirmKit`, and `setOpenAtLogin`, `openLoginSettings`, `getDefaultBrowser` and `defaultBrowserReturned` as
they are. `setNotifications` is no longer sent. `copyKit` and `saveKit` remain for the Cloud step's kit row; the Hub's Recovery Kit
step uses `downloadKit` only.

## After checkout

The page goes straight to the Cloud step (16) and sends `accountSetup('cloud')`. Its first row, "Save your Recovery Kit", shows the
progress while the vault is made ("Try again" after a failure, with a short reason), then "Save…" and "Copy", then "I've saved
it", which sends `confirmHostedKit`. Losing every device without the kit loses the library. When the account turns out to have a
vault already, this Mac is a second computer and goes to step 11, which shows its code and where to approve it.

## Prices and plans

All prices and limits live in one object, `CLOUD_PRICING`, in `welcome.js`. Plan ids (`cloud`, `cloud-plus`), names, device
counts and storage agree with `packages/cloud/plans.mjs`; `tests/onboarding_cloud_checkout.test.mjs` fails if they stop agreeing.
The launch prices ($4.89 and $48.99 for Cloud Plus) are the website's and Stripe's alone; they are not in `plans.mjs`.

The page carries the prices only to draw the plan cards before checkout opens; what is charged is on Stripe's page. On macOS the app may
open that page for a new plan (owner decision, 2026-12-19). Changing, cancelling and paying a failed renewal stay on the accounts site,
and the iPhone app shows no prices and opens no checkout (`packages/cloud/README.md`).

## Previewing without a build

`node tools/onboarding-preview/preview.mjs [output-directory]` opens the real page from disk in Chrome for Testing with the browser
side stubbed (`tools/onboarding-preview/native-stub.js`), walks every state above (page 2 with the Cloud cards off and on, the vertical cards and the scroll, the Recovery Kit step through Download,
Show in Finder, Continue, Back and "I changed my mind", the Cloud step, the Privacy default-browser switch), checks what each screen shows and writes
numbered screenshots in flow order at 950 x 560 CSS pixels, two times density. It deletes the old PNGs in that directory first.
Chrome for Testing is found through `CRESCENT_PREVIEW_CHROME`, else under `~/.cache/puppeteer/chrome`.
