# Onboarding: Crescent Cloud choice, checkout and sync checklist

Status: the page side is built; the native side is not. This note is the contract a later change implements in
`chromium/crescent/onboarding_ui.cc`. The page is `chromium/crescent/onboarding/welcome.{html,js,css}`.

## What the page now does

- **Step 9, Where should your Hub live?** The two options that run on the person's own Mac carry a Free badge and
  "Runs on your own Mac · end-to-end encrypted · no account needed". Crescent Cloud is a real option with a Paid badge and
  "We host your Hub · from $1.99/month". Hovering, focusing or choosing it (or the Cloud tab of the picture) puts the plans over the
  cloud picture on the right: a Monthly/Yearly switch and two plan cards, Crescent Cloud and Cloud Plus. Choosing a plan card
  (radio semantics, arrow keys, visible focus) and then "Continue with <plan>" goes to step 15.
- **Step 15, Crescent Cloud checkout** (new). One screen, these states:

  | State | Shows | Way out |
  | --- | --- | --- |
  | checking | spinner | none |
  | signIn | "Crescent Cloud needs an account." | "Sign in or create an account" goes to step 1; after sign-in the page returns here with the plan kept |
  | ready, `cloudCheckoutAvailable` true | plan summary, "Checkout opens in your web browser. Payments are handled by Stripe." | "Continue to secure checkout" sends `openCloudCheckout` |
  | ready, `cloudCheckoutAvailable` false | the same, and "You can already subscribe on accounts.crescentbrowser.com; this Mac will use Crescent Cloud once hosted sync arrives in an update." | the button reads "Coming soon to this Mac" and is disabled |
  | waiting | "Finish paying in your browser." and a spinner | "Open checkout again", "I closed checkout", "Choose another option"; the page asks `cloudEntitlement` every 3 s while the page is visible |
  | active | "Crescent Cloud is ready." with the plan, devices and storage | "Continue" goes to the checklist |
  | error: openFailed, offline, cancelled | what went wrong | "Try again", "Choose another option" |

  An entitlement that is already `active` when the step opens skips checkout and shows the active state.
- **Step 16, Make sure sync works** (new, at most five rows, filtered by the Hub choice). It comes after the Recovery Kit for
  "Use this Mac as my Hub", before waiting for the Hub for "Use another Mac as my Hub", and after the active state for Cloud.

  | Row | Hub on this Mac | Hub on another Mac | Cloud |
  | --- | --- | --- | --- |
  | Local network access (Needed) | yes | yes | no |
  | Open at login (Needed) | yes | no | no |
  | Notifications (Optional) | yes | yes | yes |
  | Default browser (Optional) | yes | yes | yes |

  Continuing with a Needed row off is allowed: the first press shows one line about what will not work and the button becomes
  "Continue anyway".

The existing Privacy and Mac settings steps still ask for notifications, open at login and the default browser. They were not
folded into the checklist: their toggles are read by the standalone, host-relaunch and route QA tools, and removing them would
change those flows. The checklist rows show the current state, so a setting already turned on there is not asked for again.

## The gate

Everything that talks to Crescent Cloud is behind `getState`'s `cloudCheckoutAvailable` (default false, also false when the key is
missing). While it is false the page sends **no** `cloudEntitlement` or `openCloudCheckout`, so a build without them never receives
an unknown message (an unregistered `chrome.send` name is a bug in WebUI). The native side turns it on only when this browser can
actually use hosted sync, so nobody is asked to pay for something the app cannot use. The local network rows are behind
`localNetworkStatusAvailable` the same way; while false the row shows "Not checked" and no actions.

## Native messages

All use the page's usual `chrome.send(name, [callbackId, ...args])` and answer through the callback id.

| Message | Arguments | Reply |
| --- | --- | --- |
| `getState` (existing) | none | adds `cloudCheckoutAvailable: bool` and `localNetworkStatusAvailable: bool` |
| `cloudEntitlement` | none | `{state: 'none' \| 'pending' \| 'active', plan: 'cloud' \| 'plus', devices: number, storageBytes: number}` or `{error: string}`. `plan`, `devices` and `storageBytes` are read only when `state` is `active`. `pending` means a checkout is being processed. |
| `cloudEntitlement` (event) | pushed with `webUIListenerCallback('cloudEntitlement', reply)` | the same shape; optional, the page polls anyway |
| `openCloudCheckout` | `{plan: 'cloud' \| 'plus', interval: 'month' \| 'year'}` | `{opened: true}` after the accounts site's checkout for that plan is opened in the default browser, or `{error: 'offline' \| 'failed'}` |
| `localNetworkStatus` | none | `{state: 'allowed' \| 'denied' \| 'unknown'}`. `unknown` means macOS has not asked yet. Probing may be what makes macOS show its prompt the first time. |
| `openLocalNetworkSettings` | none | nothing; opens System Settings, Privacy & Security, Local Network |

The page also reuses `accountSetup` with `lookup` to learn whether the person is signed in, and `setOpenAtLogin`,
`openLoginSettings`, `setNotifications`, `getDefaultBrowser` and `setDefaultBrowser` as they are.

## After checkout

Hosted sync does not exist in the browser yet. After the active state and the checklist, the page continues like a Mac that uses
its library on its own (import, appearance, privacy, Mac settings); native setup (`finish`) knows nothing about Cloud until the
hosted-sync client is built. That change should also make the Cloud choice a native setup state, so Welcome reopens correctly.

## Prices

All prices and limits live in one object, `CLOUD_PRICING`, in `welcome.js`. It mirrors the website's pricing page and the
accounts service's Stripe prices, and has to change with them.

## Previewing without a build

`node tools/onboarding-preview/preview.mjs [output-directory]` opens the real page from disk in Chrome for Testing with the browser
side stubbed (`tools/onboarding-preview/native-stub.js`), walks every state above, checks what each screen shows and writes
screenshots at 950 x 560 CSS pixels, two times density.
