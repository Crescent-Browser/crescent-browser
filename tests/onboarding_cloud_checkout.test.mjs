// Copyright 2026 Crescent Authors. MIT License.
// Source-level checks of the Crescent Cloud choice on the Welcome page (no browser needed; tools/onboarding-preview/preview.mjs
// runs the real page). The contract these messages follow is docs/plans/onboarding-cloud-checkout.md.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');
const js = read('chromium/crescent/onboarding/welcome.js');
const html = read('chromium/crescent/onboarding/welcome.html');
const note = read('docs/plans/onboarding-cloud-checkout.md');

test('prices and limits live in one data object', () => {
  const object = js.match(/const CLOUD_PRICING = \{[\s\S]*?\n  \};/)[0];
  for (const text of ['1.99', '19.99', '4.89', '48.99', '6.99', '69.99', 'devices: 2', 'storageGb: 1', 'devices: 6', 'storageGb: 25',
                      'Launch offer · 30% off']) assert.ok(object.includes(text), text);
  assert.match(js, /MIRRORS the website's pricing page/);
  // No price is written anywhere else in the page script or markup except as the one fallback of the option's own line.
  const outside = js.replace(object, '');
  assert.deepEqual(outside.match(/\$\d+\.\d\d/g) || [], ['$1.99'], 'only the Cloud tour caption repeats the starting price');
  assert.ok(!/\$\d+\.\d\d/.test(html.replace('from $1.99/month', '')), 'the markup has no other price');
});

test('the Cloud option is a real option, and the own-Mac options say they are free', () => {
  assert.match(html, /<button type="button" class="btn btn-ghost hub-choice hub-cloud" id="setup-cloud"(?![^>]*disabled)/);
  assert.match(html, /id="setup-cloud-tag">Paid</);
  assert.equal((html.match(/hub-tag-free/g) || []).length, 2);
  assert.equal((html.match(/Runs on your own Mac · end-to-end encrypted · no account needed/g) || []).length, 2);
});

test('nothing is sent to the browser for a feature it has not said it has', () => {
  for (const [message, flag] of [['cloudEntitlement', 'cloudCheckoutAvailable'], ['openCloudCheckout', 'cloudCheckoutAvailable'],
                                 ['localNetworkStatus', 'localNetworkAvailable'], ['openLocalNetworkSettings', null]]) {
    assert.ok(note.includes('`' + message + '`'), `${message} is in the contract note`);
    assert.ok(js.includes(`send('${message}'`), `${message} is sent`);
  }
  assert.match(js, /async function startCheckout\(\) \{\n    if \(!cloudCheckoutAvailable\(\)/);
  assert.match(js, /if \(!cloudCheckoutAvailable\(\)\) return setCloudPhase\('ready'\);\n[\s\S]*?await readEntitlement\(\)/);
  assert.match(js, /async function checkLocalNetwork\(render = true\) \{\n    if \(!localNetworkAvailable\(\)/);
  assert.match(js, /const cloudCheckoutAvailable = \(\) => state\.server\?\.cloudCheckoutAvailable === true;/);
  // The checkout step's primary button is disabled and says so while the flag is off.
  assert.match(js, /ready: open \? 'Continue to secure checkout' : 'Coming soon to this Mac'/);
});

test('the checklist has at most five rows and the right ones per Hub choice', () => {
  const rows = [...js.matchAll(/\{id: '(\w+)', icon: '[\w-]+', name: '([^']+)', needed: (true|false), kinds: \[([^\]]+)\]/g)];
  assert.ok(rows.length <= 5);
  const forKind = kind => rows.filter(row => row[4].includes(`'${kind}'`)).map(row => row[1]);
  assert.deepEqual(forKind('host'), ['localNetwork', 'login', 'notifications', 'defaultBrowser']);
  assert.deepEqual(forKind('other'), ['localNetwork', 'notifications', 'defaultBrowser']);
  assert.deepEqual(forKind('cloud'), ['notifications', 'defaultBrowser']);
  assert.deepEqual(rows.filter(row => row[3] === 'true').map(row => row[1]), ['localNetwork', 'login']);
});

test('the new steps are known to the step machinery', () => {
  assert.match(js, /'Crescent Cloud checkout', 'Make sure sync works'\]/);
  assert.match(js, /15: enterCloudCheckout,\n    16: enterChecklist,/);
  assert.match(html, /data-step="15"/);
  assert.match(html, /data-step="16"/);
});
