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

test('the Cloud option is one real button, and the own-Mac options say they are free', () => {
  assert.match(html, /<button type="button" class="btn btn-ghost hub-choice hub-cloud" id="setup-cloud"(?![^>]*disabled)/);
  assert.match(html, /id="setup-cloud-tag">Paid</);
  assert.match(html, /id="setup-cloud-soon" hidden>Coming soon</);
  assert.ok(!/to this Mac'|to this Mac</.test(html + js), '"to this Mac" read as a statement about the hardware');
  assert.equal((html.match(/hub-tag-free/g) || []).length, 2);
  assert.equal((html.match(/Runs on your own Mac · end-to-end encrypted · no subscription/g) || []).length, 2);
  assert.ok(!/no account needed/.test(html + js), 'the claim of no account is gone');
  // No second row or button for Cloud under the options, and the website is not named while the gate is off.
  assert.ok(!/cloud-pick/.test(html + js));
  assert.ok(!/accounts\.crescentbrowser\.com/.test(html + js));
  assert.match(js, /Crescent Cloud comes to Crescent Browser in a later update\./);
  // The plan cards carry a full label and no list inside the radio.
  assert.ok(!/el\('ul', \{class: 'plan-feats'/.test(js));
  assert.match(js, /card\.setAttribute\('aria-label'/);
});

test('nothing is sent to the browser for a feature it has not said it has', () => {
  for (const message of ['cloudEntitlement', 'openCloudCheckout', 'localNetworkStatus', 'openLocalNetworkSettings']) {
    assert.ok(note.includes('`' + message + '`'), `${message} is in the contract note`);
    assert.ok(js.includes(`send('${message}'`), `${message} is sent`);
  }
  assert.match(js, /async function startCheckout\(\) \{\n    if \(!cloudCheckoutAvailable\(\)/);
  assert.match(js, /if \(!cloudCheckoutAvailable\(\)\) return setCloudPhase\('ready'\);\n[\s\S]*?await readEntitlement\(\)/);
  assert.match(js, /async function checkLocalNetwork\(render = true\) \{\n    if \(!localNetworkAvailable\(\)/);
  assert.match(js, /const cloudCheckoutAvailable = \(\) => state\.server\?\.cloudCheckoutAvailable === true;/);
  // Pressing the card pays only while checkout exists here.
  assert.match(js, /if \(!cloudCheckoutAvailable\(\)\) return;\n    cloud\.auto = true;/);
  // The trial's arguments go only to a browser that says it has them.
  assert.match(js, /if \(!defaultTrialAvailable\(\)\) return send\('setDefaultBrowser'\);/);
  assert.match(js, /const defaultTrialAvailable = \(\) => state\.server\?\.defaultBrowserTrialAvailable === true;/);
});

test('local network is asked for only by the person pressing its row, and its row hides without an answer', () => {
  const body = js.match(/async function refreshChecklist\(\) \{[\s\S]*?\n  \}/)[0];
  assert.match(body, /if \(checklist\.probed\) await checkLocalNetwork\(false\)/);
  const enter = js.match(/function enterChecklist\(\) \{[\s\S]*?\n  \}/)[0];
  assert.ok(!/checkLocalNetwork/.test(enter));
  assert.match(js, /row\.id !== 'localNetwork' \|\| localNetworkAvailable\(\)/);
});

test('the checklist rows are right for each way on, with the default browser first', () => {
  const block = js.match(/const CHECK_ROWS = \[([\s\S]*?)\n  \];/)[1];
  const rows = [...block.matchAll(/\{id: '(\w+)', icon: '[\w-]+', name: '([^']+)', needed: \[([^\]]*)\], kinds: \[([^\]]+)\]/g)];
  assert.equal(rows.length, 6);
  const forKind = kind => rows.filter(row => row[4].includes(`'${kind}'`)).map(row => row[1]);
  assert.deepEqual(forKind('host'), ['defaultBrowser', 'localNetwork', 'login', 'notifications']);
  assert.deepEqual(forKind('other'), ['defaultBrowser', 'localNetwork', 'login', 'notifications']);
  // The Recovery Kit row and the "Included" row take the same place: never both, so the checklist stays under five rows.
  assert.deepEqual(forKind('cloud'), ['defaultBrowser', 'cloudKit', 'cloudHub', 'login', 'notifications']);
  assert.match(js, /\(row\.id !== 'cloudKit' \|\| \(cloudCheckoutAvailable\(\) && cloudSetup\.state !== 'cloudReady'\)\) &&/);
  assert.match(js, /\(row\.id !== 'cloudHub' \|\| !cloudCheckoutAvailable\(\) \|\| cloudSetup\.state === 'cloudReady'\)\);/);
  assert.deepEqual(rows.filter(row => row[3].includes('cloud')).map(row => row[1]), ['cloudKit']);
  assert.deepEqual(forKind('local'), ['defaultBrowser', 'notifications']);
  assert.deepEqual(rows.filter(row => row[3].includes('host')).map(row => row[1]), ['localNetwork', 'login']);
  assert.deepEqual(rows.filter(row => row[3].includes('other')).map(row => row[1]), ['localNetwork']);
  assert.match(js, /Without \$\{problems\.length > 1 \? 'these' : 'this'\}, /);
});

test('the checklist is the one place for default browser, notifications and open at login', () => {
  for (const id of ['notifications', 'notifications-detail', 'default-browser', 'default-detail', 'open-at-login-rule', 'open-at-login',
                    'open-login-settings', 'open-at-login-error'])
    assert.ok(!html.includes(`id="${id}"`), `${id} is not on an earlier step`);
  assert.ok(!/\$\('(notifications|default-browser|open-at-login)'\)/.test(js));
  assert.ok(!/function (loadDefaultBrowser|renderDefault|renderLogin)\b/.test(js));
});

test('open at login and notifications are switches that go both ways', () => {
  assert.match(js, /class: 'check-switch', role: 'switch'/);
  assert.match(js, /send\('setOpenAtLogin', on\)/);
  assert.match(js, /send\('setNotifications', on\)/);
  assert.ok(!/\['Turn on'/.test(js), 'no Turn on button is left');
});

test('the new steps are known to the step machinery', () => {
  assert.match(js, /'Crescent Cloud checkout', 'Set up Crescent'\]/);
  assert.match(js, /15: enterCloudCheckout,\n    16: enterChecklist,/);
  assert.match(html, /data-step="15"/);
  assert.match(html, /data-step="16"/);
  assert.match(js, /scene === 'cloudKit' \? 'cloudHub' : scene/);
  for (const scene of ['defaultBrowser', 'localNetwork', 'login', 'notifications', 'cloudHub'])
    assert.ok(html.includes(`data-scene="${scene}"`), scene);
});

test('the checkout hardening is in place', () => {
  // Paid goes straight to the checklist: no "Payment received" page in between.
  assert.match(js, /if \(phase === 'active'\) \{\n      clearTimeout\(cloudFlow\.poll\);\n      cloudSetup\.state = '';\n      cloudSetup\.letGo = false;\n      return openChecklist\('cloud'\);/);
  assert.ok(!/Payment received|cloudAdvanceMs/.test(js));
  assert.match(html, /data-action="cloud-self-host" hidden>I prefer free self-hosting</);
  assert.match(js, /async function retryCloud\(\)/);
  assert.match(js, /\['opening', 'waiting'\]\.includes\(cloudFlow\.phase\) \? undefined : void show\(9\)/);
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
  assert.match(js, /if \(accountPersonalHub\) return;\n    if \(!cloudCheckoutAvailable\(\)\) return;\n    cloud\.auto = true;/);
  // The checkout step decides it before it reads the subscription or opens checkout.
  const check = js.match(/async function checkCloudAccount\(\) \{[\s\S]*?\n  \}/)[0];
  assert.ok(check.indexOf("setCloudPhase('error', 'personalHub')") > 0);
  assert.ok(check.indexOf("setCloudPhase('error', 'personalHub')") < check.indexOf('readEntitlement()'));
  assert.match(js, /To move your Hub to Crescent Cloud, open Settings › Account on the computer that hosts it/);
  assert.doesNotMatch(js, /comes in a later update/);
  // While the library moves, native answers `moving` to every step: the page says so and can check again.
  assert.match(js, /\n    moving: 'Your library is moving/);
});

test('a Cloud Mac saves its Recovery Kit on the checklist, and a second Mac shows its code', () => {
  for (const message of ["send('accountSetup', 'cloud')", "cloudKitAction('saveKit')", "cloudKitAction('copyKit')", "cloudKitAction('confirmKit')"])
    assert.ok(js.includes(message), message);
  assert.match(js, /approve this Mac\. Check that it shows the code \$\{result\.hostedRequestCode/);
  // The kit itself never reaches the page: native saves or copies it.
  assert.ok(!/recoveryKit\b\s*[:=]\s*result\.|result\.kit\b/.test(js));
});

test('nobody pays from a sign-in that could not set up the vault', () => {
  const ui = read('chromium/crescent/onboarding_ui.cc');
  const open = ui.slice(ui.indexOf('void OpenCloudCheckout'), ui.indexOf('void AccountSetup'));
  // The checkout page is opened only inside the answer of the session check, and only when it refuses nothing.
  assert.ok(open.indexOf('CheckComputerSession') > 0 && open.indexOf('CheckComputerSession') < open.indexOf('OpenExternal'));
  assert.equal(open.split('OpenExternal').length, 2);
  assert.match(js, /signInAgainForCloud/);
  assert.match(js, /so checkout wasn’t opened\. Sign out/);
});
