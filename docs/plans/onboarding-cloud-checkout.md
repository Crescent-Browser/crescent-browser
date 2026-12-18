# Onboarding: Crescent Cloud choice, checkout and the set-up checklist

Status: the page and the native side are built, including hosted sync itself on macOS. The native code has been type-checked against
the Chromium 160 headers and the browser-free parts are tested (native core, policy smokes, the preview harness, an interop run against the
sync Worker under local workerd), but **it has not been built into the app or run there yet**, and no real payment or hosted account has
been used. The page is `chromium/crescent/onboarding/welcome.{html,js,css}`; the native side is `chromium/crescent/onboarding_ui.cc`,
`cloud_account.cc` and the hosted replica (`native/core/sync/desktop_replica.cc`, `chromium/crescent/sync_replica_service.cc`).

## Native now, and what is left

Built:

- `getState` reports `localNetworkStatusAvailable` (true on macOS), `defaultBrowserTrialAvailable` (true on macOS for a regular
  Profile) and `cloudCheckoutAvailable` (true on macOS when the accounts origin is the production or the development one, which
  each have their own sync service; false for a local accounts server and in the manual Hub-joining QA mode).
- `cloudEntitlement` reads `GET /api/auth/get-session` (`user.hostedAccess` alone decides `active`; `preview` counts on the
  development service only) and `GET /api/billing` (plan, and `pending` while a subscription is incomplete), both with the app's
  session. Device and storage limits are `packages/cloud/plans.mjs`'s. A failure is `{error: 'offline' | 'failed'}`. No event is
  pushed; the page polls.
- `openCloudCheckout` checks the plan and interval against fixed lists and opens `<accounts origin>/?subscribe=<plan>&interval=<interval>`
  in the default browser (which may be Crescent itself). The app never calls the checkout endpoint. **First** it asks whether this
  sign-in could set up the vault at all (`hub-setup` "ready" for a Hub that does not exist: only a computer's own session gets as far
  as `not_owner`). An email-and-password sign-in cannot, so it is answered `{error: 'computerSession'}`, no page opens, and Welcome
  offers to sign out.
- The Cloud choice is its own setup state: the Profile pref `crescent.cloud_hosted` holds the account id that chose it, written
  before anything else, so a relaunch or a reopened Welcome goes on with it. `MayImportHere` allows import for that account.
  `accountSetup` takes `cloud`, `confirmHostedKit`, `copyKit` and `saveKit`, and answers `cloudKit`, `cloudReady`,
  `cloudWaiting`, `cloudError`, `cloudMoved`, `connected` or `hubOffline`, with `hosted`, `hostedFounder`, `hostedRequestCode`,
  `hostedProblem` and `personalHub`.
- The first computer makes the vault and must save its Recovery Kit before sync counts as set up. Another computer of the account
  shows its code and waits for approval in Settings > Account on a computer already syncing.
- An account with a Personal Hub is not sent to pay: the card says that moving a Hub to Crescent Cloud comes in a later update.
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

### Step 9, Where should your Hub live?

The two options that run on the person's own Mac carry a Free badge and "Runs on your own Mac · end-to-end encrypted · no
subscription". Crescent Cloud is a real option with a Paid badge. While `cloudCheckoutAvailable` is false it also carries a
"Coming soon" tag.

The Crescent Cloud card is also the pay button. There is no separate row under the options.

- Hovering, focusing or choosing the card (or the Cloud tab of the picture) puts the plans over the cloud picture on the right:
  a Monthly/Yearly switch and two plan cards. Plan cards are radios (arrow keys, visible focus, one full spoken label each,
  for example "Crescent Cloud Plus, $48.99 per year, launch offer · 30% off, regular $69.99, 6 devices, 25 GB storage, ...").
  Choosing a plan card chooses the Cloud option too.
- Chosen, the card shows the plan live from the right half ("Cloud Plus · $48.99 / year", or "$1.99 / month" for the plain plan)
  and an inline primary-styled call to action. Before a plan is picked it says "Pick a plan on the right".
- With a plan picked and checkout available, pressing the card (or Enter anywhere on the step) pays. The card is then the step's
  only `data-primary`, so Enter cannot start "Use this Mac as my Hub" by mistake.
- With the gate off the card still shows the chosen plan, and the call to action reads "Coming soon" and does nothing,
  with "Crescent Cloud comes to Crescent Browser in a later update." under it. The website is not named.
- Hovering or focusing an own-Mac option shows that option's picture and takes the plans away from it.
- Crescent Cloud is hidden while this Mac holds an unfinished Hub (resume, starting, start error, back from the Recovery Kit) or
  shows the old-Hub choice, so a person cannot start paying for a Hub this Mac cannot give up.
- Choosing Cloud with the keyboard moves focus into the plan radiogroup (`aria-controls`). The tour's tab bar stays clickable
  while the plans show (another tab takes the plans away); the tab choice is reset when step 9 is shown again.

### Step 15, Crescent Cloud checkout

One press of the card does all of this: if the person is signed out, go to the account step and come back; read the
subscription; if there is none, open checkout; wait; when the subscription turns active, go straight on to the checklist, whose
first Cloud row is "Save your Recovery Kit". There is no "Payment received" page (owner decision, 2026-12-16).

| State | Shows | Way out |
| --- | --- | --- |
| checking | spinner | none |
| signIn | "Crescent Cloud needs an account." (only when the page was not started from the card) | "Sign in or create an account" goes to step 1; after sign-in the page returns here with the plan kept and checkout opens |
| ready, gate on | plan summary (only when checkout was opened before and is offered again) | "Continue to payment" |
| ready, gate off | the same, "Crescent Cloud comes to Crescent Browser in a later update." | the button reads "Coming soon" and is disabled |
| opening, waiting | "Finish paying in your browser." and a spinner | "Open checkout again" and "I prefer free self-hosting" side by side, "Choose another option" below; Escape does nothing |
| active | nothing: the checklist shows at once | none |
| error: offline, openFailed | what went wrong | "Try again", "Choose another option" |
| error: account | "This account needs attention first." (signed in, but `changed`, `conflict` or `rejoinFailed`) | "Try again", "Choose another option" |

Rules that came out of review:

- "I prefer free self-hosting" goes back to step 9 with Crescent Cloud let go and "Use this Mac as my Hub" in focus. A payment that went
  through all the same is not lost: step 9 reads the subscription again and the Cloud card says "... is active on your account".
- "Try again" after an error reads the subscription first and opens checkout again only when there is no payment.
- Leaving a payment (Escape, Back) is blocked while opening or waiting. "Choose another option" is allowed; when step 9
  is shown again after a checkout was opened, the page reads the subscription again and, if it is active, the card says so
  ("... is active on your account", "Continue with Crescent Cloud →").
- Polling: one request at a time (a tick is skipped while one is in flight, each read gives up after 10 s), every 3 s for the first
  90 s and every 10 s after, three failures in a row show "You're offline" (and "Try again" reads the subscription before opening
  checkout again).
- After paying, the right side no longer says "Paid, from ...". The caption is built from `CLOUD_PRICING`, and the summary's
  features come from `CLOUD_PRICING.features`.

### Step 16, Set up Crescent to work best

The checklist is the only place for the default browser, notifications and open at login. They are no longer on the Privacy and Mac
settings steps (their ids are gone; the QA tools use the checklist's). It is shown on every way on, in this order:

| Row | Hub on this Mac | Hub on another Mac | Cloud | Without multi-device sync |
| --- | --- | --- | --- | --- |
| Default browser (hero) | optional | optional | optional | optional |
| Local network access | Needed | Needed | no | no |
| Save your Recovery Kit (until saved) | no | no | Needed | no |
| Your Hub in the cloud ("Included") | no | no | once the kit is saved | no |
| Open at login | Needed | optional | optional | no |
| Notifications | optional | optional | optional | optional |

- Open at login and Notifications are switches (`role="switch"`), on and off. Open at login shows a status and "Open Login Items settings"
  instead while macOS still has to approve it, and "Not available" where it cannot be offered.
- The local-network row is hidden while `localNetworkStatusAvailable` is false. The first answer is the person's own press on
  "Allow access"; nothing is probed on entry or on focus before that. After the first answer the page looks again when the window
  gets focus back from System Settings.
- Copy by Hub choice: on the Hub Mac the local-network line says it lets the other devices on this Wi-Fi reach this Mac's Hub;
  on a joining Mac it lets Crescent find the Hub on the same Wi-Fi. The lede lists the Needed rows that are shown, or says
  nothing is needed. Continuing with a Needed row off is allowed: the first press shows "Without these, ..." in place of the
  lede and the button becomes "Continue anyway".
- The footer is sticky, so the heading stays and "Continue anyway" is never at the bottom edge at 950 x 560.
- Open at login is not offered on the "without multi-device sync" path (the owner asked for default browser and notifications
  only there); it stays in Settings.

#### The default browser hero row

A bigger row with the brand accent and a benefit line ("Links from Mail, Slack and Messages open in your Spaces."). Two choices,
and a status pill: "Default", "Trying · 7 days left" or "Not default".

- "Make Crescent my default browser" sends `setDefaultBrowser` with `{mode: 'always'}`.
- "Try it for 7 days" sends `setDefaultBrowser` with `{mode: 'trial', days: 7}`.

Native `setDefaultBrowser` takes no argument, meaning "always", or `{mode, days}`. The page sends the arguments, and shows the trial
button, only when `getState` says `defaultBrowserTrialAvailable: true`; otherwise it sends the plain message and shows one button.
What native does (built, see "Native now" above):

1. On `trial`, remember the previous default browser and the trial's end date, then make Crescent the default.
2. `getDefaultBrowser` and `default-browser-changed` report `{state: 'trial', daysLeft}` while it runs.
3. After 7 days a native top-of-window bar asks "Keep Crescent as your default browser?" with Keep and "Switch back to
   <previous browser>". That bar is native and is not part of this page.

#### The right half

A showcase replaces the Hub picture on this step. Its default picture is the default browser; it follows the hovered or focused
row: links from Mail, Slack and Messages landing in a Space as tabs; a pin on the phone appearing on the Mac over Wi-Fi; the Hub
awake and tabs waiting at login; two quiet notifications; and, for Cloud, the Hub in the cloud that keeps syncing while the Mac
is off. Each is SVG with gentle CSS motion and stands still under `prefers-reduced-motion`.

## The gate

Everything that talks to Crescent Cloud is behind `getState`'s `cloudCheckoutAvailable` (default false, also false when the key is
missing). While it is false the page sends **no** `cloudEntitlement` or `openCloudCheckout`. The native side turns it on only when
this browser can actually use hosted sync, so nobody is asked to pay for something the app cannot use. The local-network row is
behind `localNetworkStatusAvailable`, and the trial's arguments behind `defaultBrowserTrialAvailable`, the same way.

Why the gates matter, verified in Chromium 160: a `chrome.send` name that the WebUI never registered reaches
`DUMP_WILL_BE_NOTREACHED` in the browser process (`content/browser/webui/web_ui_impl.cc`, `ProcessWebUIMessage`). In a
non-official dev or QA build that is fatal (the browser process crashes). In an official build it is only reported, and the page's
promise for that message never resolves. So a page must not send a name the browser does not have.

## Native messages

All use the page's usual `chrome.send(name, [callbackId, ...args])` and answer through the callback id.

| Message | Arguments | Reply |
| --- | --- | --- |
| `getState` (existing) | none | adds `cloudCheckoutAvailable`, `localNetworkStatusAvailable` and `defaultBrowserTrialAvailable`, all bool |
| `cloudEntitlement` | none | `{state: 'none' \| 'pending' \| 'active', plan: 'cloud' \| 'cloud-plus', devices: number, storageBytes: number}` or `{error: string}`. `plan`, `devices` and `storageBytes` are read only when `state` is `active`. `pending` means a checkout is being processed. A `lapsed` account billing state (`packages/cloud/plans.mjs`) is `none` here. |
| `cloudEntitlement` (event) | pushed with `webUIListenerCallback('cloudEntitlement', reply)` | the same shape; optional, the page polls anyway |
| `openCloudCheckout` | `{plan: 'cloud' \| 'cloud-plus', interval: 'month' \| 'year'}` | `{opened: true}` after the accounts site's checkout for that plan is opened in the default browser, or `{error: 'offline' \| 'failed' \| 'computerSession'}` |
| `localNetworkStatus` | none | `{state: 'allowed' \| 'denied' \| 'unknown'}`. `unknown` means macOS has not asked yet. Probing is what makes macOS show its prompt the first time, which is why the page sends it only from the person's own press. |
| `openLocalNetworkSettings` | none | nothing; opens System Settings, Privacy & Security, Local Network |
| `setDefaultBrowser` | none, or `{mode: 'always'}`, or `{mode: 'trial', days: 7}` | the existing default-browser info; `{state: 'trial', daysLeft}` while a trial runs |

The page also reuses `accountSetup` with `lookup` to learn whether the person is signed in, and `setOpenAtLogin`,
`openLoginSettings`, `setNotifications`, `getDefaultBrowser` and `defaultBrowserReturned` as they are.

## After checkout

The page goes straight to the checklist and sends `accountSetup('cloud')`. Its first row, "Save your Recovery Kit", shows the
progress while the vault is made ("Try again" after a failure, with a short reason), then "Save file" and "Copy", then "I've saved
it", which sends `confirmHostedKit`. Losing every device without the kit loses the library. When the account turns out to have a
vault already, this Mac is a second computer and goes to step 11, which shows its code and where to approve it.

## Prices and plans

All prices and limits live in one object, `CLOUD_PRICING`, in `welcome.js`. Plan ids (`cloud`, `cloud-plus`), names, device
counts and storage agree with `packages/cloud/plans.mjs`; `tests/onboarding_cloud_checkout.test.mjs` fails if they stop agreeing.
The launch prices ($4.89 and $48.99 for Cloud Plus) are the website's and Stripe's alone; they are not in `plans.mjs`.

`packages/cloud/README.md` says apps contain no checkout or pricing logic. This page does carry the prices, to draw the plan
cards before checkout opens. The owner is to settle which way that goes (move the numbers to a service the page reads, or amend
the README); until then the object has one place to change.

## Previewing without a build

`node tools/onboarding-preview/preview.mjs [output-directory]` opens the real page from disk in Chrome for Testing with the browser
side stubbed (`tools/onboarding-preview/native-stub.js`), walks every state above, checks what each screen shows and writes
numbered screenshots in flow order at 950 x 560 CSS pixels, two times density. It deletes the old PNGs in that directory first.
Chrome for Testing is found through `CRESCENT_PREVIEW_CHROME`, else under `~/.cache/puppeteer/chrome`.
