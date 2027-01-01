// Copyright 2026 Crescent Authors. MIT License.
// Source-level checks of the Crescent Cloud choice on the Welcome page (no browser needed; tools/onboarding-preview/preview.mjs
// runs the real page). The contract these messages follow is docs/plans/onboarding-cloud-checkout.md.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import {PLANS} from '../packages/cloud/plans.mjs';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');
const js = read('chromium/crescent/onboarding/welcome.js');
const html = read('chromium/crescent/onboarding/welcome.html');
const note = read('docs/plans/onboarding-cloud-checkout.md');

// The page's own price object, evaluated on its own.
function pricing() {
  const source = js.match(/const CLOUD_PRICING = (\{[\s\S]*?\n  \});/)[1];
  return new Function(`return ${source}`)();
}

test('prices and limits live in one data object', () => {
  const object = js.match(/const CLOUD_PRICING = \{[\s\S]*?\n  \};/)[0];
  for (const text of ['1.99', '19.99', '4.89', '48.99', '6.99', '69.99', 'devices: 2', 'storageGb: 1', 'devices: 6', 'storageGb: 25',
                      'Launch offer · 30% off']) assert.ok(object.includes(text), text);
  assert.match(js, /MIRRORS the website's pricing page/);
  // No price is written anywhere else in the page script or markup.
  const outside = js.replace(object, '');
  assert.deepEqual(outside.match(/\$\d+\.\d\d/g) || [], [], 'no other price is written in the script');
  assert.ok(!/\$\d+\.\d\d/.test(html), 'the markup has no price');
});

test('the plans agree with the account service on ids, devices and storage', () => {
  const plans = pricing().plans;
  assert.deepEqual(Object.keys(plans).sort(), Object.keys(PLANS).sort());
  for (const [id, plan] of Object.entries(PLANS)) {
    assert.equal(plans[id].name, plan.name, `${id} name`);
    assert.equal(plans[id].devices, plan.devices, `${id} devices`);
    assert.equal(plans[id].storageGb * 1_000_000_000, plan.bytes, `${id} storage`);
  }
  // Regular prices are the service's; the launch price is the website's alone.
  assert.equal(Math.round(plans.cloud.price.month * 100), PLANS.cloud.monthlyCents);
  assert.equal(Math.round(plans.cloud.price.year * 100), PLANS.cloud.annualCents);
  assert.equal(Math.round(plans['cloud-plus'].regularPrice.month * 100), PLANS['cloud-plus'].monthlyCents);
  assert.equal(Math.round(plans['cloud-plus'].regularPrice.year * 100), PLANS['cloud-plus'].annualCents);
  assert.ok(!/'plus'/.test(js.match(/const CLOUD_PRICING[\s\S]*?const cloudCheckoutAvailable/)[0]), 'the old plan id is gone');
});

test('page 2 has a plan card per plan, each with one real button, and Free says it is free', () => {
  assert.match(html, /<div class="plan-cards" id="plan-cards"/);
  // The cards are built once from the plans' own data (CLOUD_PRICING) plus Free, and each has its own button.
  assert.match(js, /Object\.keys\(CLOUD_PRICING\.plans\)\.map\(id => \[id, choiceName\(id\)\]\)/);
  // Page 2 calls the choices Self-host (free), Cloud and Cloud Plus; the products keep Crescent Cloud and Crescent Cloud Plus.
  assert.match(js, /const CHOICE_NAMES = \{free: 'Self-host \(free\)', cloud: 'Cloud', 'cloud-plus': 'Cloud Plus'\};/);
  assert.match(js, /el\('button', \{type: 'button', class: 'btn btn-ghost plan-go'/);
  assert.match(js, /button: 'Continue free'/);
  assert.match(js, /Syncs your devices from this Mac, over Wi\\u2011Fi or your VPN\./);
  // The Free card is titled "Free"; it has no second "Free" badge beside the title.
  assert.ok(!/hub-tag-free/.test(js + html), 'the Free badge is gone');
  // Cloud is part of the release: nothing in Welcome says "Coming soon" or promises a later update.
  assert.ok(!/coming soon|later update|not in this version/i.test(html + js), 'a promise of a future update is still in Welcome');
  assert.match(js, /const NOT_OFFERED = 'This accounts server doesn’t offer Crescent Cloud\.';/);
  assert.ok(!/to this Mac'|to this Mac</.test(html + js), '"to this Mac" read as a statement about the hardware');
  assert.ok(!/no account needed/.test(html + js), 'the claim of no account is gone');
  // No second row or button for Cloud under the options, and the website is not named while the gate is off.
  assert.ok(!/cloud-pick/.test(html + js));
  assert.ok(!/accounts\.crescentbrowser\.com/.test(html + js));
  // The old Cloud option, its tabs and its second preview are gone; so is the plans' panel on this page.
  for (const gone of ['setup-cloud', 'hub-cloud-preview', 'tour-choices-cloud', 'chooseCloudOption', 'renderCloudCard']) assert.ok(!(html + js).includes(gone), `${gone} is still in Welcome`);
  // The checkout step's plan cards carry a full label and no list inside the radio.
  assert.ok(!/el\('ul', \{class: 'plan-feats'/.test(js));
  assert.match(js, /card\.setAttribute\('aria-label'/);
});

test('nothing is sent to the browser for a feature it has not said it has', () => {
  for (const message of ['cloudEntitlement', 'openCloudCheckout']) {
    assert.ok(note.includes('`' + message + '`'), `${message} is in the contract note`);
    assert.ok(js.includes(`send('${message}'`), `${message} is sent`);
  }
  assert.match(js, /async function startCheckout\(\) \{\n    if \(!cloudCheckoutAvailable\(\)/);
  assert.match(js, /if \(!cloudCheckoutAvailable\(\)\) return setCloudPhase\('ready'\);\n[\s\S]*?await readEntitlement\(\)/);
  assert.match(js, /const cloudCheckoutAvailable = \(\) => state\.server\?\.cloudCheckoutAvailable === true;/);
  // Pressing a plan's button pays only while checkout exists here.
  assert.match(js, /if \(accountPersonalHub \|\| !cloudCheckoutAvailable\(\) \|\| !CLOUD_PRICING\.plans\[id\]\) return;\n    cloud\.plan = id;\n    cloud\.auto = true;/);
  // Welcome no longer asks about the local network or offers the default-browser trial: only Privacy's switch sends the plain setDefaultBrowser, at Finish.
  assert.ok(!/localNetworkStatus|openLocalNetworkSettings|defaultTrialAvailable|tryDefault/.test(js));
  assert.equal([...js.matchAll(/send\('setDefaultBrowser'/g)].length, 1);
});

test('after paying nothing is asked: no checklist, no Recovery Kit and no Open at login in the Cloud way', () => {
  // (the Recovery Kit step that is left, 10, is the Personal Hub's)
  for (const gone of ['data-step="16"', 'checklist', 'CHECK_ROWS', 'cloudKit', 'saveCloudKit', 'Open at login', 'setOpenAtLogin', 'openLoginSettings', 'Set up Crescent', 'showcase'])
    assert.ok(!(html + js).includes(gone), `${gone} is still in Welcome`);
  const ui = read('chromium/crescent/onboarding_ui.cc');
  assert.ok(!/confirmHostedKit|HostedKit\(\)|SetOpenAtLogin|hostedRequestCode/.test(ui));
  assert.ok(!/id: 'notifications'|id: 'defaultBrowser'|id: 'localNetwork'|setNotifications|data-scene="/.test(js + html));
});

test('the default browser is Privacy’s first switch, on until turned off, applied by Finish', () => {
  assert.match(html, /<div class="rules">\s*<!--[^>]*-->\s*<div class="rule" id="default-rule" hidden>\s*<span id="default-label">Make Crescent your default browser/);
  assert.match(html, /id="default-browser"[^>]*aria-checked="true"|aria-checked="true"[^>]*id="default-browser"/);
  assert.match(js, /const defaultChoice = \{on: true, info: null, asked: false\};/);
  assert.match(js, /await applyDefaultBrowser\(\);/);
});

test('the checkout step is the last one the step machinery knows', () => {
  assert.match(js, /'Crescent Cloud checkout'\];/);
  assert.match(js, /15: enterCloudCheckout,\n  \};/);
  assert.match(html, /data-step="15"/);
});

test('the checkout hardening is in place', () => {
  // Paid sets the library up on the same page and goes on by itself: no "Payment received" page in between.
  assert.match(js, /if \(phase === 'active'\) \{\n      clearTimeout\(cloudFlow\.poll\);\n      return void runCloudSetup\(\);/);
  assert.ok(!/Payment received|cloudAdvanceMs/.test(js));
  assert.match(html, /data-action="cloud-self-host" hidden>I prefer free self-hosting</);
  assert.match(js, /async function retryCloud\(\)/);
  assert.match(js, /\['opening', 'waiting', 'setup'\]\.includes\(cloudFlow\.phase\) \? undefined : chooseAnotherWay\(\)/);
  assert.match(js, /if \(cloudFlow\.inflight\) return pollCloud\(\)/);
  assert.match(js, /\+\+cloudFlow\.errors >= 3/);
  assert.match(js, /async function recheckCloud\(\)/);
  // The caption is built from the price object, with nothing written in the sentence.
  assert.match(js, /Paid, from \$\{money\(cheapestMonthly\(\)\)\}\/month/);
});

test('the design note says what native must do', () => {
  for (const text of ['DUMP_WILL_BE_NOTREACHED', 'MayImportHere', 'defaultBrowserTrialAvailable', 'Keep Crescent as your default browser',
                      'packages/cloud/README.md'])
    assert.ok(note.includes(text), text);
});

test('an account with a Personal Hub is told so and never sent to pay', () => {
  assert.match(js, /if \(accountPersonalHub \|\| !cloudCheckoutAvailable\(\) \|\| !CLOUD_PRICING\.plans\[id\]\) return;\n    cloud\.plan = id;\n    cloud\.auto = true;/);
  // Page 2 shows why there is no button on a Crescent Cloud card of such an account.
  assert.match(js, /To move your Personal Hub here, open Settings › Account on your Hub/);
  // The checkout step decides it before it reads the subscription or opens checkout.
  const check = js.match(/async function checkCloudAccount\(\) \{[\s\S]*?\n  \}/)[0];
  assert.ok(check.indexOf("setCloudPhase('error', 'personalHub')") > 0);
  assert.ok(check.indexOf("setCloudPhase('error', 'personalHub')") < check.indexOf('readEntitlement()'));
  assert.match(js, /To move your Hub to Crescent Cloud, open Settings › Account on the computer that hosts it/);
  assert.doesNotMatch(js, /comes in a later update/);
  // While the library moves, native answers `moving` to every step: the page says so and can check again.
  assert.match(js, /\n    moving: 'Your library is moving/);
});

test('a second Mac on Crescent Cloud is told to choose Allow on the other computer, with the number both show', () => {
  assert.match(js, /Check that the window there shows \$\{result\.hostedNumber\}, then choose/);
  assert.ok(!/lets this Mac in by itself|nothing to approve/.test(js));
  assert.ok(!/'Approve this Mac|and approve this Mac|hostedRequestCode/.test(js));
  // No kit ever reaches the page.
  assert.ok(!/recoveryKit\b\s*[:=]\s*result\.|result\.kit\b/.test(js));
});

test('a PC starts a Cloud library and buys its plan as a Mac does, and still is not linked to a Hub through the account', () => {
  const rules = read('chromium/crescent/cloud_account_policy.h'), ui = read('chromium/crescent/onboarding_ui.cc');
  assert.match(rules, /constexpr bool MayFoundCloudLibrary\(\) \{ return true; \}/);
  assert.match(rules, /constexpr bool MayBuyCloudPlan\(\) \{ return true; \}/);
  assert.match(rules, /constexpr bool MayLinkThroughAccount\(\) \{ return !BUILDFLAG\(IS_WIN\); \}/);
  // Everything the checkout step asks the browser for is built on both: the window, the plan's state, opening the page and saying how it ended.
  for (const part of ['class CheckoutWindow', 'std::unique_ptr<CheckoutWindow> checkout_window_', 'void ShowCheckout(', 'account->HostedEntitlement(', 'account->HostedCheckout(',
                      'return account && account->HostedAvailable();']) {
    const before = ui.slice(0, ui.indexOf(part));
    assert.ok(before.length, part);
    const guard = before.slice(before.lastIndexOf('#if BUILDFLAG('));
    assert.match(guard, /^#if BUILDFLAG\(IS_MAC\) \|\| BUILDFLAG\(IS_WIN\)\r?\n/, part);
    assert.ok(!/#endif|#else/.test(guard), part);
  }
});

test('checkout opens in a window of this browser, for the account that is signed in', () => {
  const ui = read('chromium/crescent/onboarding_ui.cc'), account = read('chromium/crescent/cloud_account.cc');
  const open = ui.slice(ui.indexOf('void OpenCloudCheckout'), ui.indexOf('"Download Recovery Kit" on the Recovery Kit step'));
  // The payment page goes to a small window; only "manage", for a plan that is already there, opens the default browser.
  assert.match(open, /OpenQuickWindowForSignIn\(profile\(\), page\)/);
  assert.equal(open.split('OpenExternal').length, 2);
  assert.match(open, /FindBool\("manage"\)\.value_or\(false\)\) \{\n\s+platform_util::OpenExternal\(cloud::CloudAccount::ServiceOrigin\(\)\)/);
  // The page comes from a computer-only route, which refuses a sign-in that could not set up the vault, and only Stripe's own address is opened.
  const ask = account.slice(account.indexOf('void CloudAccount::HostedCheckout('), account.indexOf('void CloudAccount::HostedEntitlement('));
  assert.match(ask, /\/api\/computers\/checkout/);
  assert.match(ask, /ParseHostedCheckout\(response\)/);
  assert.match(ask, /AccountHasPersonalHub\(\)/);
  assert.ok(!/subscribe=/.test(ui + account + js), 'the old link to the accounts page is still used');
  assert.match(js, /signInAgainForCloud/);
  assert.match(js, /so checkout wasn’t opened\. Sign out/);
});

test('a PC that another computer overtakes while making the library goes on as one that joins', () => {
  const account = read('chromium/crescent/cloud_account.cc');
  // Welcome asks 'cloud' again while the setup is busy: once another computer's library was found, that only looks and the choice to make one is not written again.
  const setup = account.slice(account.indexOf('void CloudAccount::OnboardingSetup('));
  assert.ok(setup.indexOf('hosted_elsewhere_ == AccountId()) action = "lookup";') < setup.indexOf('SetString(kCloudHostedPref, AccountId())'));
  assert.match(account, /hosted_elsewhere_ = AccountId\(\);\r?\n#endif\r?\n\s+AbandonHosted\("lookup"/);
  // A claim that lost says nothing of a Hub: the vault that won is looked up, once.
  const claim = account.slice(account.indexOf('void CloudAccount::ClaimHostedVault('), account.indexOf('void CloudAccount::OnHostedBound('));
  assert.match(claim, /status == 409 && error == "hub_conflict"\) \{\r?\n\s+self->SendHostedAccount\("GET", kHostedHubPath/);
  assert.equal(claim.split('ClaimHostedVault(').length, 2, 'a lost claim is never claimed again from here');
});
