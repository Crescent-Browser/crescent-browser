// Copyright 2026 Crescent Authors. MIT License.
// The first-run Welcome window, run: the real welcome.html and welcome.js in a very small DOM (tests/helpers/mini_dom.mjs), with the browser's answers made up by each test.
// Page 1 only signs in; page 2 is "How will you use Crescent?"; Import follows the sync choice; the last real step plays "You’re all set." and closes the window.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import {test} from 'node:test';
import {Event, HOLD, loadWelcome, onboardingDir} from './helpers/mini_dom.mjs';

const html = readFileSync(join(onboardingDir, 'welcome.html'), 'utf8');
const js = readFileSync(join(onboardingDir, 'welcome.js'), 'utf8');

const SERVER = {importAvailable: true, mode: 'spectrum', theme: 'prism', socialProviders: ['apple', 'google', 'microsoft'], cloudCheckoutAvailable: true};
// What accountSetup answers: by the action the page sent (the first argument), with `lookup` the default.
const account = (replies, fallback) => ([action]) => (Object.hasOwn(replies, action) ? replies[action] : replies.lookup ?? fallback);
const SOURCES = [
  {id: 'arc', name: 'Arc', found: true, letter: 'A', color: '#f4c', profiles: 1},
  {id: 'chrome', name: 'Google Chrome', found: true, letter: 'C', color: '#4a8'},
  {id: 'firefox', name: 'Firefox', found: false, letter: 'F', color: '#e66'},
  {id: 'safari', name: 'Safari', found: false, letter: 'S', color: '#38f'},
];
const load = (answers = {}, options = {}) => loadWelcome({server: {...SERVER, ...(options.server || {})}, answers: {detectSources: SOURCES, ...answers}, ...options});
const shownCards = page => [...page.$('plan-cards').children].filter(card => !card.hidden).map(card => card.dataset.planCard);
async function slide(page, count) {
  const range = page.$('device-count');
  range.value = String(count);
  range.dispatchEvent(new Event('input'));
  await page.settle();
}
async function openDevices(page) {
  if (page.$('devices-panel').hidden) page.click('use-devices');
  await page.settle();
}

test('every id the script looks up is in the page or made by the script', () => {
  const ids = new Set([...html.matchAll(/\sid="([^"]+)"/g)].map(m => m[1]));
  const made = [...js.matchAll(/\bid: ['`]([^'`]+)['`]/g)].map(m => m[1].replace(/\$\{[^}]+\}/g, '*'));
  const missing = [...new Set([...js.matchAll(/\$\('([^']+)'\)/g)].map(m => m[1]))].filter(id => !ids.has(id) &&
    !made.some(pattern => new RegExp('^' + pattern.replace(/[.*+?^${}()|[\]\\]/g, c => (c === '*' ? '.*' : '\\' + c)) + '$').test(id)) && !/^tour-label-/.test(id) && id !== 'plan-go-free');
  assert.deepEqual(missing, []);
});

// ---- page 1: only signs in ----
test('page 1 only signs in: no local-only exit, no browser-import notice', async () => {
  for (const gone of ['setup-continue', 'setup-continue-hint', 'source-notice', 'Coming from Arc or Dia', 'Use without multi-device sync']) {
    assert.ok(!html.includes(gone) && !js.includes(gone), `${gone} is still in Welcome`);
  }
  const page = await load({accountSetup: account({lookup: {state: 'guest'}})});
  assert.equal(page.step, 1);
  const first = page.document.querySelector('.step[data-step="1"]');
  const buttons = first.querySelectorAll('button').map(button => button.textContent.trim());
  assert.ok(buttons.some(text => /Apple/.test(text)) || page.$('setup-social') !== null);
  assert.ok(!buttons.some(text => /without|just this mac|skip/i.test(text)), `page 1 offers a way on: ${buttons}`);
  assert.equal(first.querySelector('#sources'), null, 'page 1 has an import card');
  assert.equal(first.querySelector('[data-action="browse-local"]'), null);
});

test('a browser without sync leaves out the account and Hub steps: Welcome starts at Import, or at Appearance without an importer, and has no way back before it', async () => {
  const asked = [];
  const answer = {accountSetup: args => { asked.push(args); return {state: 'guest'}; }};
  const withImport = await load(answer, {server: {syncAvailable: false, importAvailable: true}});
  assert.equal(withImport.step, 2);
  assert.equal(withImport.$('import-back').hidden, true);
  const without = await load(answer, {server: {syncAvailable: false, importAvailable: false}, reducedMotion: true});
  assert.equal(without.step, 5);
  assert.equal(without.$('look-back').hidden, true);
  for (const step of [1, 2, 9, 10, 11, 13, 14, 15]) {
    without.window.crescentWelcome.show(step);
    await without.settle();
    assert.equal(without.step, 5, `step ${step} is shown without sync`);
  }
  assert.deepEqual(asked, [], 'the account service was asked');
});

// A Windows computer that may join a library and not host one (sync_client::MayJoin without phone_sync::PhoneSyncAvailable).
const PC = {server: {syncAvailable: false, joinAvailable: true}, platform: 'Win32'};

test('a PC that can only join: it signs in first, page 2 offers only this computer and says where a Hub comes from, and no step that makes one is shown', async () => {
  const signedOut = await load({accountSetup: account({lookup: {state: 'guest'}})}, PC);
  assert.equal(signedOut.step, 1);
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})}, PC);
  assert.equal(page.step, 9);
  assert.ok(!page.$('use-choices').hidden && page.$('use-devices').hidden && page.$('devices-panel').hidden);
  assert.equal(page.$('use-local').querySelector('.use-title').textContent, 'Just this PC');
  assert.match(page.$('hub-status').textContent, /Set it up on a Mac first, then sign in to the same account here/);
  for (const step of [10, 13, 15]) {
    page.window.crescentWelcome.show(step);
    await page.settle();
    assert.notEqual(page.step, step, `step ${step} makes a Hub or a Cloud library`);
  }
});

test('a PC needs no account: “Use just this PC” on page 1 goes past Import where the browser offers none, to Appearance, and claims nothing', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'guest'}})}, PC);
  assert.ok(page.visible('setup-local'));
  page.click('setup-local');
  await page.settle();
  assert.equal(page.step, 5);
  assert.ok(page.visible('look-back'));
  assert.deepEqual(page.messages('accountSetup').filter(m => m.args[0] !== 'lookup'), []);
  // A Mac shows the step in any case, and so does a PC that can import.
  const importing = await load({accountSetup: account({lookup: {state: 'guest'}})}, {...PC, server: {...PC.server, importAvailable: true}});
  importing.click('setup-local');
  await importing.settle();
  assert.equal(importing.step, 2);
});

test('on a PC, Import says “PC”, offers no passwords and says what the open browser held', async () => {
  // What the browser answers there: no Keychain note and no passwords item (onboarding_ui.cc DetectSources).
  const sources = [
    {id: 'chrome', name: 'Chrome', found: true, letter: 'C', color: '#4a8', tags: ['Bookmarks'], keychainNote: '', passwordsItem: ''},
    {id: 'firefox', name: 'Firefox', found: false, letter: 'F', color: '#e66', tags: []},
  ];
  const previewSources = [{id: 'chrome', name: 'Chrome', profiles: [{token: 'one', name: 'One', items: 3}],
    heldNote: 'Chrome is open, so some of its files couldn’t be read. Quit it, then go Back and choose Review import again.'}];
  const page = await load({accountSetup: account({lookup: {state: 'guest'}}), detectSources: sources, previewSources},
    {...PC, server: {...PC.server, importAvailable: true}});
  page.click('setup-local');
  await page.settle();
  page.mutated();  // (what the script has written since the page was read is worded as it arrives)
  assert.equal(page.step, 2);
  assert.match(page.$('sources-status').textContent, /on this PC/);
  assert.match(page.$('sources').textContent, /Not on this PC/);
  const chooser = page.document.querySelector('.step[data-step="2"]').textContent;
  page.click('sources-continue');
  await page.settle();
  page.mutated();
  assert.equal(page.step, 3);
  const review = page.$('review').textContent;
  assert.match(review, /Chrome is open, so some of its files couldn’t be read/);
  assert.equal(page.$('review').querySelectorAll('[data-passwords]').length, 0);
  assert.doesNotMatch(chooser + review, /\bMac\b|macOS|Keychain|password/i);
});

test('only a signed-out PC is offered that: not a Mac, and not once there is an account to answer for', async () => {
  const mac = await load({accountSetup: account({lookup: {state: 'guest'}})});
  assert.ok(!mac.visible('setup-local'));
  const offline = await load({accountSetup: account({lookup: {state: 'unavailable'}})}, PC);
  assert.ok(!offline.visible('setup-local'));
});

test('a PC the account can’t link to its Hub asks for the pairing code, sends it once, and says when it did not work', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'pairingCode', joined: false}, pairCode: {state: 'connecting', joined: false}})}, PC);
  page.mutated();  // (what the script has written since the page was read is worded as it arrives)
  assert.equal(page.step, 11);
  assert.equal(page.$('title-11').textContent, 'Connect this PC to your Hub.');
  assert.match(page.$('client-message').textContent, /can’t connect this PC to your Hub through your account yet\. Paste a pairing code/);
  assert.ok(page.visible('pair-code') && page.visible('client-signout'));
  assert.ok(!page.visible('client-retry') && !page.visible('client-network'));
  page.$('pair-code-text').value = '  crescent-pair://v2?d=abc  ';
  page.$('pair-code').dispatchEvent(new Event('submit', {cancelable: true}));
  await page.settle();
  assert.deepEqual(page.messages('accountSetup').filter(m => m.args[0] === 'pairCode').map(m => m.args.slice(0, 2)), [['pairCode', 'crescent-pair://v2?d=abc']]);
  assert.equal(page.$('pair-code-text').value, '', 'the code is kept in the page');
  assert.ok(!page.visible('pair-code'));
  // The Hub did not take it.
  page.answer('accountSetup', account({lookup: {state: 'pairingCode', joined: false, codeRefused: true}}));
  await page.advance(5100);
  page.mutated();
  assert.ok(page.visible('pair-code'));
  assert.match(page.$('client-message').textContent, /That code didn’t connect this PC/);
});

test('a PC that joins reads "PC" for itself and "computer" for one that may be either; nobody else sees a change', async () => {
  const lookup = {accountSetup: account({lookup: {state: 'guest'}})};
  const pc = await load(lookup, PC);
  pc.mutated();  // (what the script has written since the page was read)
  const shown = () => pc.document.body.textContent;
  assert.ok(!/\b[Tt]his Mac\b|Hub Mac|other Mac|host Mac|\bMacs\b/.test(shown()), shown().match(/.{40}(this Mac|Hub Mac|other Mac|host Mac|Macs).{20}/i)?.[0]);
  assert.match(pc.$('client-per-mac-note').textContent, /Privacy and computer settings are saved on each computer/);
  assert.match(pc.$('pull-status').textContent, /Connecting to your Hub computer…/);
  // What the script writes later goes through the same words.
  const {window} = pc;
  for (const source of [js, readFileSync(join(onboardingDir, 'pull.js'), 'utf8')]) {
    const code = source.replace(/(^|\s)\/\/ .*$/gm, '');  // (not the comments)
    for (const [, literal] of code.matchAll(/['`]((?:[^'`\\\n]|\\.)*\bMacs?\b(?:[^'`\\\n]|\\.)*)['`]/g)) {
      const left = window.CrescentPcWords(literal).match(/\bMacs?\b/);
      // (What a PC that hosts nothing is told of a Mac, element ids, and a sentence built from parts.)
      if (left) assert.match(literal, /Sign in with|on a Mac first|a Mac, then|mac-|^Mac$|^\} Mac to sync/, literal);
    }
  }
  // (the one sentence built from parts, as it reads)
  assert.equal(window.CrescentPcWords('Update Crescent Browser on your first Mac to sync this Mac.'), 'Update Crescent Browser on your first computer to sync this PC.');
  for (const [name, options] of [['a PC that cannot join', {server: {syncAvailable: false}, platform: 'Win32'}], ['a Mac', {server: {joinAvailable: true}}]]) {
    const other = await load(lookup, options);
    other.mutated();
    assert.match(other.$('client-per-mac-note').textContent, /Privacy and Mac settings are saved on each Mac/, name);
  }
});

// A Windows computer as it ships: it hosts its own Hub or joins one, and buys a Crescent Cloud plan and makes that library, as a Mac does.
const HOSTING_PC = {server: {syncAvailable: true, joinAvailable: true, cloudCheckoutAvailable: true}, platform: 'Win32'};

test('a PC hosts too: page 2 offers Self-host and the Crescent Cloud plans, continuing free claims the Hub, and the words are the PC’s', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, claim: {state: 'starting'}})}, HOSTING_PC);
  assert.equal(page.step, 9);
  await openDevices(page);
  assert.ok(page.visible('devices-panel'));
  page.mutated();
  for (const [count, cards] of [[2, ['free', 'cloud', 'cloud-plus']], [5, ['free', 'cloud-plus']], [50, ['free']]]) {
    await slide(page, count);
    assert.deepEqual(shownCards(page), cards, `${count} devices`);
    assert.equal(page.$('plan-limit').hidden, cards.length > 1, `${count} devices`);
  }
  await slide(page, 2);
  page.mutated();
  const free = page.$('plan-cards').children.find(c => c.dataset.planCard === 'free');
  assert.equal(free.querySelector('.plan-card-text').textContent, 'Syncs your devices from this PC, over Wi‑Fi or your VPN.');
  free.querySelector('[data-plan-go]').click();
  await page.settle();
  assert.deepEqual(page.messages('accountSetup').filter(m => m.args[0] !== 'lookup').map(m => m.args[0]), ['claim']);
  assert.equal(page.step, 13);
});

test('where no Crescent Cloud plan is sold, page 2 offers Self-host alone and says nothing about plans', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})}, {server: {cloudPlansSold: false}});
  await openDevices(page);
  for (const count of [2, 50]) {
    await slide(page, count);
    assert.deepEqual(shownCards(page), ['free'], `${count} devices`);
    assert.ok(page.$('plan-limit').hidden, `${count} devices: nothing about plans that are not sold`);
  }
});

test('a PC buys a plan and starts its library from Welcome: payment in its own window, then Import, and it is “this PC” throughout', async () => {
  let entitlement = {state: 'none'};
  let made = {state: 'cloudError', hosted: true, hostedFounder: false};
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, get cloud() { return made; }}), cloudEntitlement: () => entitlement,
                           openCloudCheckout: {opened: true}}, {...HOSTING_PC, server: {...HOSTING_PC.server, importAvailable: true}});
  await openDevices(page);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'cloud').querySelector('[data-plan-go]').click();
  await page.settle();
  assert.equal(page.step, 15);
  assert.deepEqual(page.messages('openCloudCheckout').map(m => ({...m.args[0]})), [{plan: 'cloud', interval: 'month'}]);
  entitlement = {state: 'active', plan: 'cloud', devices: 2, storageBytes: 1e9};
  made = {state: 'conflict'};
  page.window.cr.webUIListenerCallback('cloudCheckoutEnded', 'paid');
  await page.settle();
  await page.advance(1100);
  await page.settle();
  page.mutated();
  assert.equal(page.$('cloud-lede').textContent, 'Crescent Cloud can’t be set up for this account on this PC.');
  made = {state: 'cloudReady', hosted: true, hostedFounder: true};
  page.click('cloud-primary');
  await page.settle();
  await page.advance(100);
  assert.equal(page.step, 2);
  assert.ok(!page.visible('import-back'), 'the library exists: there is no other choice to go back to');
});

test('a PC that hosts is still usable without an account, and names no Keychain when its Hub does not start', async () => {
  const signedOut = await load({accountSetup: account({lookup: {state: 'guest'}})}, HOSTING_PC);
  assert.equal(signedOut.step, 1);
  assert.ok(signedOut.visible('setup-local'));
  const failed = {state: 'hostError', hubError: 'SECRETS_UNAVAILABLE', canReleaseStart: true};
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, claim: {state: 'starting'}})}, HOSTING_PC);
  await openDevices(page);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'free').querySelector('[data-plan-go]').click();
  await page.settle();
  page.answer('accountSetup', account({lookup: failed, retryStart: failed}));
  await page.advance(1100);
  page.mutated();
  assert.equal(page.$('hub-start-note').textContent, 'Windows didn’t let Crescent protect the sync keys just now. Choose Try again. If it keeps happening, restart this PC.');
  assert.equal(page.$('hub-start-local').textContent.trim(), 'Use just this PC');
});

test('when the account service cannot be reached, page 1 says so and offers Check again', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'unavailable'}})});
  assert.equal(page.step, 1);
  assert.match(page.$('setup-message').textContent, /couldn’t reach your account/);
  assert.ok(page.visible('setup-retry'));
  assert.equal(page.$('setup-retry').textContent.trim(), 'Check again');
  const before = page.messages('accountSetup').length;
  page.click('setup-retry');
  await page.settle();
  assert.ok(page.messages('accountSetup').length > before, 'Check again asks again');
});

// ---- page 2: how will you use Crescent? ----
test('a signed-in account with no Hub lands on page 2 with the two ways and no Hub wording', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  assert.equal(page.step, 9);
  assert.equal(page.$('title-9').textContent, 'How will you use Crescent?');
  const section = page.document.querySelector('.step[data-step="9"]');
  assert.ok(!/Hub/.test(page.$('use-choices').textContent), 'the two ways do not say "Hub"');
  assert.equal(page.$('use-local').querySelector('.use-title').textContent, 'Just this Mac');
  assert.equal(page.$('use-local-detail').textContent, 'Everything stays on this computer. You can add devices later in Settings.');
  assert.equal(page.$('use-devices').querySelector('.use-title').textContent, 'On several devices — sync pages and pins');
  assert.equal(page.$('use-devices-detail').textContent, 'Keep your Spaces, pins and Today tabs the same on your Mac, iPhone and other computers.');
  assert.ok(page.$('devices-panel').hidden, 'the slider is under "On several devices" until it is chosen');
  assert.equal(section.querySelector('[data-action="wait-for-hub"]'), null);
  assert.ok(!/Use another Mac as my Hub/.test(html + js), 'the other-Mac choice is gone');
  assert.equal(page.$('use-devices').getAttribute('aria-expanded'), 'false');
});

test('the slider is a native range from 2 to 7 or more with its label and value text', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  await openDevices(page);
  const range = page.$('device-count');
  assert.equal(range.getAttribute('type'), 'range');
  assert.equal(range.getAttribute('min'), '2');
  assert.equal(range.getAttribute('max'), '7');
  assert.equal(range.value, '2');
  assert.equal(page.$('device-count-label').textContent, 'How many devices? (computers, tablets and phones)');
  assert.equal(page.$('device-count-label').getAttribute('for'), 'device-count');
  assert.equal(page.$('device-count-text').textContent, '2 devices');
  assert.equal(range.getAttribute('aria-valuetext'), '2 devices');
  await slide(page, 5);
  assert.equal(page.$('device-count-text').textContent, '5 devices');
  assert.equal(range.getAttribute('aria-valuetext'), '5 devices');
  assert.match(html, /<span>2<\/span><span>7\+<\/span>/, 'the scale under the slider');
  await slide(page, 7);
  assert.equal(page.$('device-count-text').textContent, '7 or more devices');
  assert.equal(range.getAttribute('aria-valuetext'), '7 or more devices');
});

test('the plan cards that fit: 2 devices all three, 3 to 6 Free and Cloud Plus, 7 and more only Free with the limit said', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  await openDevices(page);
  const expected = {2: ['free', 'cloud', 'cloud-plus'], 3: ['free', 'cloud-plus'], 4: ['free', 'cloud-plus'], 6: ['free', 'cloud-plus'], 7: ['free']};
  for (const [count, cards] of Object.entries(expected)) {
    await slide(page, Number(count));
    assert.deepEqual(shownCards(page), cards, `${count} devices`);
    assert.equal(page.$('plan-limit').hidden, cards.length > 1, `${count} devices: limit line`);
  }
  assert.equal(page.$('plan-limit').textContent, 'Crescent Cloud plans cover up to 6 devices.');
});

test('each plan card says what it is, from the plans’ own data, with one button that goes on', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  await openDevices(page);
  const card = id => page.$('plan-cards').children.find(c => c.dataset.planCard === id);
  const text = (id, selector) => card(id).querySelector(selector).textContent;
  // Self-host (free)
  assert.equal(text('free', '.plan-card-name'), 'Self-host (free)');
  assert.equal(text('free', '.plan-card-text'), 'Syncs your devices from this Mac, over Wi\u2011Fi or your VPN.');
  assert.equal(card('free').querySelector('[data-plan-go]').textContent, 'Continue free');
  assert.ok(/this Mac/.test(text('free', '.plan-card-text')), 'the free card still says this Mac does the work');
  // No badge on any card: a card’s name is the whole of its title row.
  for (const id of ['free', 'cloud', 'cloud-plus']) assert.equal(card(id).querySelectorAll('.hub-tag').length, 0, `${id} has no badge`);
  // Cloud: up to 2 devices · 1 GB, monthly price
  assert.equal(text('cloud', '.plan-card-name'), 'Cloud');
  assert.equal(text('cloud', '.plan-card-line'), 'Up to 2 devices · 1 GB');
  assert.equal(text('cloud', '.plan-card-now'), '$1.99');
  assert.equal(text('cloud', '.plan-card-per'), '/ month');
  assert.equal(card('cloud').querySelector('[data-plan-go]').textContent, 'See plan →');
  // Cloud Plus: up to 6 devices · 25 GB, the launch offer with the regular price struck
  assert.equal(text('cloud-plus', '.plan-card-name'), 'Cloud Plus');
  assert.equal(text('cloud-plus', '.plan-card-line'), 'Up to 6 devices · 25 GB');
  assert.equal(text('cloud-plus', '.plan-card-now'), '$4.89');
  assert.equal(text('cloud-plus', '.plan-card-was'), '$6.99');
  assert.equal(text('cloud-plus', '.plan-card-offer'), 'Launch offer · 30% off');
  for (const id of ['free', 'cloud', 'cloud-plus']) assert.equal(card(id).querySelectorAll('button').length, 1, `${id} has one button`);
});

test('Cloud cards say when the plan is already active, when this accounts server has no Cloud, and when the account has a Personal Hub', async () => {
  // No hosted sync on this accounts server (a local test server): the cards stay, the button is the same one, disabled, and the note says why in plain words. Never “Coming soon”.
  let page = await load({accountSetup: account({lookup: {state: 'choose'}})}, {server: {cloudCheckoutAvailable: false}});
  await openDevices(page);
  const card = (p, id) => p.$('plan-cards').children.find(c => c.dataset.planCard === id);
  for (const id of ['cloud', 'cloud-plus']) {
    assert.ok(!card(page, id).hidden, `${id} stays visible`);
    assert.equal(card(page, id).querySelector('[data-plan-go]').textContent, 'See plan →', `${id} keeps its button`);
    assert.ok(card(page, id).querySelector('[data-plan-go]').disabled, `${id} cannot be pressed`);
    assert.equal(card(page, id).querySelector('.plan-card-note').textContent, 'This accounts server doesn’t offer Crescent Cloud.', `${id} says why`);
  }
  assert.ok(!card(page, 'free').querySelector('[data-plan-go]').disabled, 'Self-host (free) still goes on');
  assert.doesNotMatch(page.document.querySelector('.step[data-step="9"]').textContent, /coming soon|later update|not in this version/i);
  // Already active on the account: seen at checkout, and said on page 2 when the person comes back to it.
  page = await load({accountSetup: account({lookup: {state: 'choose'}, cloud: {state: 'unavailable'}}), cloudEntitlement: {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9}});
  await openDevices(page);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'cloud-plus').querySelector('[data-plan-go]').click();
  await page.advance(100);
  assert.equal(page.step, 15, 'an active plan sets the library up at once');
  assert.equal(page.$('title-15').textContent, 'Your library isn’t set up yet.');
  page.click('cloud-other');
  await page.advance(100);
  assert.equal(page.step, 9);
  await openDevices(page);
  assert.equal(card(page, 'cloud-plus').querySelector('.plan-card-note').textContent, 'Cloud Plus is active on your account');
  assert.equal(card(page, 'cloud-plus').querySelector('[data-plan-go]').textContent, 'Continue with Cloud →');
  // A Personal Hub: told why, no button.
  page = await load({accountSetup: account({lookup: {state: 'choose', personalHub: true}})});
  await openDevices(page);
  assert.match(card(page, 'cloud').querySelector('.plan-card-note').textContent, /To move your Personal Hub here, open Settings › Account on your Hub/);
  assert.ok(card(page, 'cloud').querySelector('[data-plan-go]').hidden);
});

// Just this Mac goes straight to Import: no default-browser or notifications page between (the default browser is Privacy’s first switch now).
test('Just this Mac continues in one click: local is claimed, then Import — no checklist in between', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}})});
  assert.equal(page.step, 9);
  page.click('use-local');
  await page.settle();
  assert.deepEqual(page.messages('accountSetup').filter(m => m.args[0] === 'local').length, 1);
  assert.equal(page.step, 2, 'Import is on the screen after the one click');
  assert.ok(page.$('title-2').textContent.length > 0);
  await page.advance(2000);
  assert.equal(page.step, 2, 'and stays there');
});

test('Continue free sends the claim and goes on to the Personal Hub starting', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, claim: {state: 'starting'}})});
  await openDevices(page);
  const free = page.$('plan-cards').children.find(c => c.dataset.planCard === 'free').querySelector('[data-plan-go]');
  assert.ok(!free.disabled);
  free.click();
  await page.settle();
  assert.equal(page.messages('accountSetup').filter(m => m.args[0] === 'claim').length, 1);
  assert.equal(page.step, 13);
});

// ---- an email-and-password sign-in cannot make a Hub (the accounts service refuses it: computer_session_required) ----
const EMAIL_WORDS = 'This sign-in can’t set up sync on this Mac yet. Sign out, then sign in with Apple, Google or Microsoft — or choose Just this Mac.';
async function emailSignIn(extra = {}) {
  const page = await load({accountSetup: account({lookup: {state: 'choose', accountHasNoHub: true}, claim: {state: 'computerSession', accountHasNoHub: true},
    local: {state: 'local'}, signOut: {state: 'guest'}, ...extra})});
  await openDevices(page);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'free').querySelector('[data-plan-go]').click();
  await page.settle();
  return page;
}

test('Continue free with an email sign-in says why in its own words, never “can’t reach your account”', async () => {
  const page = await emailSignIn();
  assert.equal(page.messages('accountSetup').filter(m => m.args[0] === 'claim').length, 1);
  assert.equal(page.step, 9, 'the page stays on “How will you use Crescent?”, it does not wait on a Hub that cannot start');
  assert.equal(page.$('hub-status').textContent, EMAIL_WORDS);
  assert.equal(page.$('title-9').textContent, 'How will you use Crescent?');
  const everything = page.$('title-9').textContent + page.$('hub-status').textContent + page.$('setup-message').textContent;
  assert.ok(!/reach your account|internet connection/.test(everything), 'not the words for an account that could not be reached');
  // What is left: Sign out and Just this Mac, one click each. No Check again (waiting changes nothing), no slider, no plan cards.
  assert.ok(page.visible('use-local') && !page.$('use-local').disabled);
  assert.ok(page.visible('hub-signout'));
  assert.ok(!page.visible('hub-retry'), 'no Check again');
  assert.ok(!page.visible('use-devices') && !page.visible('plan-cards') && !page.visible('device-count'), 'nothing on several devices can be set up with this sign-in');
  // It does not ask the service again by itself.
  const asked = page.messages('accountSetup').length;
  await page.advance(30000);
  assert.equal(page.messages('accountSetup').length, asked, 'nothing is sent while the person reads it');
});

test('after that answer Just this Mac goes on to Import in one click, and Sign out is one click that sends only the sign-out', async () => {
  const local = await emailSignIn();
  local.click('use-local');
  await local.settle();
  assert.equal(local.messages('accountSetup').filter(m => m.args[0] === 'local').length, 1);
  assert.equal(local.step, 2, 'Import is on the screen after the one click');
  const out = await emailSignIn();
  const before = out.messages('accountSetup').length;
  out.click('hub-signout');
  await out.settle();
  assert.deepEqual(out.messages('accountSetup').slice(before).map(m => m.args[0]), ['signOut']);
  assert.equal(out.step, 1, 'signed out: back to the sign-in page');
});

test('the same answer to a lookup is shown on page 2 too, with the same two ways out', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'computerSession', accountHasNoHub: true}, local: {state: 'local'}})});
  assert.equal(page.step, 9);
  assert.equal(page.$('hub-status').textContent, EMAIL_WORDS);
  assert.ok(page.visible('use-local') && page.visible('hub-signout') && !page.visible('hub-retry') && !page.visible('use-devices'));
});

test('a Crescent Cloud plan’s button goes on to payment with that plan', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}}), cloudEntitlement: {state: 'none'}, openCloudCheckout: {opened: true}});
  await openDevices(page);
  await slide(page, 5);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'cloud-plus').querySelector('[data-plan-go]').click();
  await page.settle();
  assert.equal(page.window.crescentWelcome.cloud.plan, 'cloud-plus');
  assert.ok([15].includes(page.step) || page.window.crescentWelcome.cloud.auto || page.messages('openCloudCheckout').length > 0, 'checkout is entered');
});

test('a press anywhere on a plan card is a press on its button, and does nothing where the button cannot be pressed', async () => {
  const answers = {accountSetup: account({lookup: {state: 'choose'}}), cloudEntitlement: {state: 'none'}, openCloudCheckout: {opened: true}};
  let page = await load(answers);
  await openDevices(page);
  cardOf(page, 'cloud-plus').querySelector('.plan-card-price').click();
  await page.settle();
  assert.equal(page.step, 15);
  assert.equal(page.window.crescentWelcome.cloud.plan, 'cloud-plus');
  assert.equal(page.messages('openCloudCheckout').length, 1, 'one press opens checkout once');

  page = await load(answers);
  await openDevices(page);
  cardOf(page, 'free').querySelector('.plan-card-name').click();
  await page.settle();
  assert.equal(page.messages('accountSetup').filter(m => JSON.stringify(m).includes('claim')).length, 1, 'the Self-host card claims once');

  page = await load(answers, {server: {cloudCheckoutAvailable: false}});
  await openDevices(page);
  cardOf(page, 'cloud').click();
  await page.settle();
  assert.equal(page.step, 9, 'a card whose button is off goes nowhere');
  assert.equal(page.messages('openCloudCheckout').length, 0);
});

// ---- the checkout window ----
async function atCheckout(answers = {}) {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}}), cloudEntitlement: {state: 'none'}, openCloudCheckout: {opened: true}, ...answers});
  await openDevices(page);
  await slide(page, 5);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'cloud-plus').querySelector('[data-plan-go]').click();
  await page.settle();
  assert.equal(page.step, 15);
  return page;
}
const checkoutEnded = async (page, how) => { page.window.cr.webUIListenerCallback('cloudCheckoutEnded', how); await page.settle(); };
const phase = page => page.window.crescentWelcome.cloud.phase;

test('checkout waits beside its own window, and a paid one is confirmed by the account, not by the window', async () => {
  let entitlement = {state: 'none'};
  let made = {state: 'busy'};
  const page = await atCheckout({cloudEntitlement: () => entitlement, accountSetup: account({lookup: {state: 'choose'}, get cloud() { return made; }})});
  assert.equal(phase(page), 'waiting');
  assert.equal(page.$('title-15').textContent, 'Finish paying in the checkout window.');
  assert.ok(page.visible('cloud-reopen') && page.visible('cloud-wait'));
  await checkoutEnded(page, 'paid');
  assert.equal(page.step, 15, 'the window says paid, but the plan is not active yet');
  assert.equal(page.$('title-15').textContent, 'Confirming your payment…');
  assert.ok(!page.visible('cloud-reopen') && !page.visible('cloud-self-host') && page.visible('cloud-wait'), 'nothing offers to pay again');
  entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9};
  await page.advance(1100);
  await page.settle();
  // The library is made on the same page, with nothing to press; Import opens by itself once it is there.
  assert.equal(page.step, 15);
  assert.equal(page.$('title-15').textContent, 'Setting up your library.');
  for (const id of ['cloud-primary', 'cloud-back', 'cloud-other', 'cloud-reopen', 'cloud-self-host', 'cloud-pricing']) assert.ok(!page.visible(id), id);
  await page.advance(13000);
  assert.ok(page.visible('cloud-other'), 'a setup that takes long is not a dead end');
  made = {state: 'cloudReady', hosted: true, hostedFounder: true};
  await page.advance(800);
  await page.settle();
  assert.equal(page.step, 2);
  assert.ok(!page.visible('import-back'), 'the library exists: there is no other choice to go back to');
  assert.deepEqual(page.messages('accountSetup').map(call => call[0]).filter(action => /kit/i.test(action)), [], 'no Recovery Kit is asked for');
});

test('a library that could not be made says why on the checkout page, with Try again and a way back', async () => {
  let made = {state: 'cloudError', hosted: true, hostedFounder: true, hostedProblem: 'Your Crescent Cloud plan is not active.'};
  const page = await atCheckout({cloudEntitlement: () => ({state: 'active', plan: 'cloud', devices: 2, storageBytes: 1e9}),
                                 accountSetup: account({lookup: {state: 'choose'}, get cloud() { return made; }})});
  await page.advance(3100);
  await page.settle();
  assert.equal(page.step, 15);
  assert.equal(page.$('cloud-lede').textContent, 'Your Crescent Cloud plan is not active.');
  assert.ok(page.visible('cloud-other') && page.visible('cloud-back') && !page.visible('cloud-pricing'));
  assert.equal(page.$('cloud-primary').textContent, 'Try again');
  made = {state: 'cloudReady', hosted: true, hostedFounder: true};
  page.click('cloud-primary');
  await page.settle();
  await page.advance(100);
  assert.equal(page.step, 2);
});

test('a computer that finds the library made already goes to Import, and one that comes second waits to be let in', async () => {
  let page = await load({accountSetup: account({lookup: {state: 'cloudReady', hosted: true, hostedFounder: true}})});
  await page.advance(100);
  assert.equal(page.step, 2);
  page = await load({accountSetup: account({lookup: {state: 'cloudWaiting', hosted: true, hostedNumber: '482 913'}})});
  await page.advance(100);
  assert.equal(page.step, 11);
  assert.equal(page.$('title-11').textContent, 'Waiting for your other computer.');
  assert.match(page.$('client-message').textContent, /Check that the window there shows 482 913, then choose Allow, and your library comes over\./);
});

// ---- Appearance after an import that brings its own look ----
test('an import from Arc or Dia, or of a Crescent export, skips Appearance both ways; any other import keeps it', async () => {
  for (const [id, tags, look, after] of [
    ['arc', ['Spaces', 'Pinned & folders', 'Favorites'], false, 7], ['dia', ['Bookmarks', 'Open tabs'], false, 6],
    ['crescent', ['Spaces & looks', 'Favorites'], false, 7], ['chrome', ['Bookmarks', 'Open tabs'], true, 6]]) {
    const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}}), getImportedSources: [{id, tags}]},
                            {server: {favoritesAvailable: true}});
    page.click('use-local');
    await page.settle();
    await page.advance(50);
    page.click('skip-import');  // (the import itself ran earlier: what it brought is the browser's answer)
    await page.settle();
    assert.equal(page.step, look ? 5 : after, id);
    if (look) continue;
    // Arc's and Dia's companion themes are still chosen, for a Space whose own look did not come across.
    assert.deepEqual(page.messages('setTheme').length, id === 'crescent' ? 0 : 1, id);
    page.document.querySelector(`.step[data-step="${after}"] [data-action="back"]`).click();
    await page.settle();
    assert.equal(page.step, 2, `Back from step ${after} skips it too (${id})`);
  }
});

test('Continue while the import still runs skips Appearance too; one whose sheet closed with nothing saved does not', async () => {
  for (const [id, tags, closed, step] of [['arc', ['Spaces', 'Favorites'], false, 7], ['arc', ['Spaces', 'Favorites'], true, 5], ['chrome', ['Bookmarks'], false, 5]]) {
    const page = await load({
      accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}}), getImportedSources: [],
      detectSources: [{id, name: id, found: true, tags}], previewSources: [{id, profiles: [{token: 'one', name: 'One'}]}],
      openImport: 'opened', importSheetOpen: !closed, getImportProgress: [],
      importRuns: ([runs]) => runs.map(run => ({run, known: true, saved: false, closed, source: id})),
    }, {server: {favoritesAvailable: true, importAvailable: true}});
    page.click('use-local');
    await page.settle();
    await page.advance(50);
    page.click('sources-continue');
    await page.settle();
    page.click('start-import');
    await page.settle();
    await page.advance(1000);
    assert.equal(page.step, 4, 'the import runs');
    page.document.querySelector('.step[data-step="4"] [data-primary]').click();
    await page.settle();
    assert.equal(page.step, step, `${id}${closed ? ', stopped' : ''}`);
  }
});

test('a Mac that joined the account’s library skips Appearance and Favorites both ways: its looks come with the library', async () => {
  const page = await load({accountSetup: {state: 'connected', joined: true}}, {server: {favoritesAvailable: true}});
  for (let i = 0; i < 4 && page.step !== 11; i++) await page.advance(1000);
  assert.equal(page.step, 11);
  assert.match(page.$('client-per-mac-note').textContent, /tabs and looks come from/);
  page.click('client-continue');
  await page.settle();
  assert.equal(page.step, 7);
  assert.equal(page.messages('setTheme').length, 0);
  page.document.querySelector('.step[data-step="7"] [data-action="back"]').click();
  await page.settle();
  assert.equal(page.step, 11);
});

test('a checkout window closed without paying says so, keeps looking, and can be opened again', async () => {
  for (const [how, words] of [['closed', /window was closed/], ['cancelled', /weren’t charged/]]) {
    const page = await atCheckout();
    await checkoutEnded(page, how);
    assert.equal(page.$('title-15').textContent, 'Checkout isn’t finished.', how);
    assert.match(page.$('cloud-lede').textContent, words);
    assert.ok(!page.visible('cloud-wait') && page.visible('cloud-reopen') && page.visible('cloud-other'), how);
    const asked = page.messages('cloudEntitlement').length;
    await page.advance(3100);
    await page.settle();
    assert.ok(page.messages('cloudEntitlement').length > asked, 'a payment made just before closing is still found');
    page.click('cloud-reopen');
    await page.settle();
    assert.equal(page.messages('openCloudCheckout').length, 2);
    assert.equal(page.$('title-15').textContent, 'Finish paying in the checkout window.');
  }
});

test('paying after going back to the plan cards still shows the plan there', async () => {
  let entitlement = {state: 'none'};
  const page = await atCheckout({cloudEntitlement: () => entitlement});
  page.click('cloud-other');
  await page.settle();
  assert.equal(page.step, 9);
  entitlement = {state: 'active', plan: 'cloud-plus', devices: 6, storageBytes: 25e9};
  await checkoutEnded(page, 'paid');
  assert.equal(page.step, 9);
  const card = page.$('plan-cards').children.find(c => c.dataset.planCard === 'cloud-plus');
  assert.equal(card.querySelector('.plan-card-note').textContent, 'Cloud Plus is active on your account');
});

test('an account that already has a plan is not sold another: its account page opens instead', async () => {
  const page = await atCheckout({openCloudCheckout: ([choice]) => choice.manage ? {opened: true} : {error: 'subscribed'}});
  assert.equal(phase(page), 'error');
  assert.equal(page.$('title-15').textContent, 'This account already has a plan.');
  assert.equal(page.$('cloud-primary').textContent, 'Open account page');
  page.click('cloud-primary');
  await page.settle();
  assert.deepEqual(page.messages('openCloudCheckout').map(m => ({...m.args[0]})), [{plan: 'cloud-plus', interval: 'month'}, {manage: true}]);
  assert.equal(phase(page), 'waiting');
  assert.equal(page.$('title-15').textContent, 'Check your plan.');
  assert.ok(!page.visible('cloud-reopen'));
});

// ---- an account that has a library skips page 2 ----
test('a signed-in account that already has a Hub never sees page 2: this Mac goes to join it', async () => {
  for (const state of ['waiting', 'connecting', 'connected', 'hubOffline']) {
    const page = await load({accountSetup: account({lookup: {state, joined: false}})});
    assert.equal(page.step, 11, state);
    assert.ok(!page.visible('use-choices'), state);
  }
  // A Hub on this very Mac, finished: also not asked how to use Crescent.
  const own = await load({accountSetup: account({lookup: {state: 'initialized'}})});
  assert.equal(own.step, 11);
});

// ---- the Hub asks its person about this Mac ----
test('while the Hub asks, Welcome says where to allow this Mac and shows the number to compare', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'connecting', joined: false, checkNumber: '123 456'}})});
  assert.equal(page.step, 11);
  assert.equal(page.$('title-11').textContent, 'Allow this Mac on your Hub.');
  assert.equal(page.$('client-message').textContent, 'A window opened on the computer that is your Hub. Check that it shows 123 456, then choose Allow there.');
  // No number yet (the Hub has not answered): the plain words.
  page.answer('accountSetup', account({lookup: {state: 'connecting', joined: false}}));
  await page.advance(5100);
  assert.equal(page.$('title-11').textContent, 'Connecting to your Hub.');
});

test('a Mac the Hub did not allow says so, asks again only when told to, and can be left', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'hubDenied', joined: false}, retryEnrollment: {state: 'connecting', joined: false}})});
  assert.equal(page.step, 11);
  assert.equal(page.$('title-11').textContent, 'Your Hub didn’t allow this Mac.');
  assert.match(page.$('client-message').textContent, /Nothing on this Mac changed/);
  assert.ok(page.visible('client-signout'));
  assert.equal(page.$('client-retry').textContent, 'Ask again');
  const looks = page.messages('accountSetup').length;
  await page.advance(20000);
  assert.equal(page.messages('accountSetup').length, looks, 'it asked again by itself');
  page.click('client-retry');
  await page.settle();
  assert.equal(page.messages('accountSetup').at(-1).args[0], 'retryEnrollment');
  assert.equal(page.$('title-11').textContent, 'Connecting to your Hub.');
  assert.equal(page.$('client-retry').textContent, 'Check again');
});

// ---- the Hub start page ----
async function hubStartFailing(reply, extra = {}) {
  const answers = {accountSetup: account({
    lookup: {state: 'choose'}, claim: {state: 'starting'}, retryStart: {state: 'starting'}, local: {state: 'local'},
    ...extra,
  })};
  const page = await load(answers);
  await openDevices(page);
  page.$('plan-cards').children.find(c => c.dataset.planCard === 'free').querySelector('[data-plan-go]').click();
  await page.settle();
  assert.equal(page.step, 13);
  // The Hub did not start.
  page.answer('accountSetup', account({lookup: reply, retryStart: reply, ...extra}));
  await page.advance(1100);
  return page;
}
const keychain = {state: 'hostError', hubError: 'SECRETS_UNAVAILABLE', message: 'The Keychain wouldn’t protect the sync keys right now.', canRelease: true, canReleaseStart: true};

test('the Hub start page says what to do when macOS refused the Keychain, and names the way out “Use just this Mac”', async () => {
  const page = await hubStartFailing(keychain);
  assert.equal(page.step, 13);
  assert.equal(page.$('title-13').textContent, 'Your Personal Hub didn’t start.');
  assert.equal(page.$('hub-start-note').textContent,
    'macOS didn’t let Crescent use the Keychain. Choose Try again, and when macOS asks, enter your Mac login password and choose Always Allow.');
  assert.equal(page.$('hub-start-local').textContent.trim(), 'Use just this Mac');
  assert.ok(page.visible('hub-start-local') && page.visible('hub-start-retry'));
  // Another error shows the browser's own words.
  const other = await hubStartFailing({state: 'hostError', message: 'The port is busy.', canReleaseStart: true});
  assert.equal(other.$('hub-start-note').textContent, 'The port is busy.');
});

test('Try again sends a new start and shows it starting again, never a silent no-op', async () => {
  const page = await hubStartFailing(keychain);
  const before = page.messages('accountSetup').filter(m => m.args[0] === 'retryStart').length;
  page.click('hub-start-retry');
  assert.equal(page.$('hub-start-note').textContent, 'Starting your Personal Hub again…', 'the page shows the start at once');
  assert.ok(page.$('hub-start-retry').disabled);
  await page.advance(50);
  assert.equal(page.messages('accountSetup').filter(m => m.args[0] === 'retryStart').length, before + 1);
  // It fails the same way again: the page says so, and says it tried again.
  assert.equal(page.step, 13);
  assert.match(page.$('hub-start-tried').textContent, /^Tried again at /);
  assert.ok(!page.$('hub-start-tried').hidden);
  assert.ok(!page.$('hub-start-retry').disabled);
  // The account answering "resumeHost" (the reservation is held, the Hub is not running) is a failed start too, not a bounce to page 2.
  page.answer('accountSetup', account({lookup: {state: 'resumeHost'}, retryStart: {state: 'resumeHost', message: 'Not started.'}}));
  page.click('hub-start-retry');
  await page.advance(50);
  assert.equal(page.step, 13);
  assert.equal(page.$('title-13').textContent, 'Your Personal Hub didn’t start.');
});

for (const [name, reply] of [
  ['the give-back is refused (conflict)', {state: 'conflict', conflict: 'other'}],
  ['the give-back fails (releaseFailed)', {state: 'releaseFailed'}],
  ['the account cannot be reached (unavailable)', {state: 'unavailable'}],
  ['the account is busy for good (busy)', {state: 'busy'}],
  ['the browser never answers', HOLD],
]) {
  test(`Use just this Mac always leaves the Hub start page when ${name}`, async () => {
    const page = await hubStartFailing(keychain, {releaseStart: reply});
    page.click('hub-start-local');
    await page.settle();
    // The person is on the next page at once, whatever the answer to giving the reservation back.
    assert.equal(page.step, 2, 'Import is on the screen');
    assert.equal(page.messages('accountSetup').filter(m => m.args[0] === 'releaseStart').length >= 1, true, 'the reservation is given back if it can be');
    await page.advance(15000);
    assert.equal(page.step, 2, 'and stays there');
  });
}

test('Use just this Mac goes on even when the reservation cannot be given back at all, and then says local when it can', async () => {
  // No give-back offered (canReleaseStart false): the page still leaves, and nothing is sent to give anything back.
  const page = await hubStartFailing({...keychain, canReleaseStart: false});
  page.click('hub-start-local');
  await page.settle();
  assert.equal(page.step, 2);
  assert.equal(page.messages('accountSetup').filter(m => m.args[0] === 'releaseStart').length, 0);
  // The give-back works (choose): this Mac is then asked to be local-only.
  const ok = await hubStartFailing(keychain, {releaseStart: {state: 'choose'}});
  ok.click('hub-start-local');
  await ok.advance(100);
  assert.equal(ok.step, 2);
  assert.ok(ok.messages('accountSetup').some(m => m.args[0] === 'local'), 'local-only is recorded once the reservation is free');
});

// ---- the account has no Hub yet but this Mac cannot host one ----
test('an account with no Hub that this Mac cannot host for goes on from page 2 with just this Mac, and can sign out', async () => {
  const conflict = {state: 'conflict', conflict: 'leftover', accountHasNoHub: true};
  const page = await load({accountSetup: account({lookup: conflict})});
  assert.equal(page.step, 9);
  assert.match(page.$('hub-status').textContent, /leftover sync data/);
  assert.ok(page.visible('use-local'));
  assert.ok(!page.visible('use-devices'), 'several devices is not offered where this Mac cannot host');
  assert.ok(page.visible('hub-signout'));
  assert.ok(page.visible('hub-retry'));
  // An account that has a Hub, refused, stays on page 1 with Check again and Sign out only.
  const refused = await load({accountSetup: account({lookup: {state: 'conflict', conflict: 'relationship', accountHasNoHub: false}})});
  assert.equal(refused.step, 1);
  assert.ok(refused.visible('setup-retry') && refused.visible('setup-signout'));
});

test('Just this Mac from that refusal goes to Import, and Back from Appearance returns to Import', async () => {
  const conflict = {state: 'conflict', conflict: 'leftover', accountHasNoHub: true};
  const page = await load({accountSetup: account({lookup: conflict})});
  page.click('use-local');
  await page.advance(50);
  assert.equal(page.step, 2, 'Import is not skipped');
  page.click('skip-import');
  await page.settle();
  assert.equal(page.step, 5);
  page.document.querySelector('.step[data-step="5"] [data-action="back"]').click();
  await page.settle();
  assert.equal(page.step, 2);
});

// ---- an earlier Hub still on this Mac ----
test('an earlier Hub on this Mac keeps its notice with Retire and Just this Mac, and Free reconnects it', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'oldHub', oldHub: true}})});
  assert.equal(page.step, 9);
  assert.ok(page.visible('old-hub'));
  assert.ok(!page.visible('use-choices'));
  assert.ok(page.visible('old-hub-retire'));
  assert.equal(page.$('title-9').textContent, 'Your Hub is on another Mac now.');
  // The Free card says the earlier Hub is reused.
  const choose = await load({accountSetup: account({lookup: {state: 'choose', oldHub: true}})});
  await openDevices(choose);
  assert.match(choose.$('plan-cards').children.find(c => c.dataset.planCard === 'free').querySelector('.plan-card-note').textContent, /Your earlier Hub is still on this Mac/);
});

// ---- Import ----
test('Import is step 2 for everyone: found browsers can be chosen, the others are greyed out as “Not on this Mac” and cannot be focused', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}})});
  page.click('use-local');
  await page.settle();
  await page.advance(50);
  assert.equal(page.step, 2);
  assert.equal(page.$('title-2').textContent, 'Bring your browser with you.');
  const tiles = page.$('sources').children;
  assert.deepEqual(tiles.map(t => t.dataset.source), ['arc', 'chrome', 'firefox', 'safari'], 'found browsers first');
  for (const tile of tiles) {
    const found = tile.dataset.found === 'true';
    assert.equal(tile.disabled, !found, `${tile.dataset.source} disabled`);
    assert.equal(tile.querySelector('.badge-missing')?.textContent ?? '', found ? '' : 'Not on this Mac');
    assert.equal(tile.getAttribute('aria-label').endsWith(found ? 'found on this Mac' : 'not on this Mac'), true);
  }
  // Found ones are chosen to begin with and can be turned off; a click on one that is not here changes nothing.
  assert.equal(tiles[0].getAttribute('aria-checked'), 'true');
  tiles[0].click();
  assert.equal(tiles[0].getAttribute('aria-checked'), 'false');
  assert.equal(page.window.crescentWelcome.selected.length, 1);
  assert.match(page.$('sources-status').textContent, /Found 2 browsers on this Mac/);
  assert.ok(page.visible('skip-import') && page.$('skip-import').textContent.trim() === 'Start fresh');
  // Start fresh skips.
  page.click('skip-import');
  await page.settle();
  assert.equal(page.step, 5);
});

test('Import’s status says “it” for one browser found and “them” for more', async () => {
  const status = async found => {
    const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}}), detectSources: SOURCES.map(s => ({...s, found: found.includes(s.id)}))});
    page.click('use-local');
    await page.settle();
    await page.advance(50);
    assert.equal(page.step, 2);
    return page.$('sources-status').textContent;
  };
  assert.equal(await status(['arc']), 'Found 1 browser on this Mac. Review import brings it over; Start fresh skips this.');
  assert.equal(await status(['arc', 'chrome']), 'Found 2 browsers on this Mac. Review import brings them over; Start fresh skips this.');
  assert.equal(await status(['arc', 'chrome', 'safari']), 'Found 3 browsers on this Mac. Review import brings them over; Start fresh skips this.');
});

test('with no browser found, Import says so and Start fresh is the way on', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}}), detectSources: SOURCES.map(s => ({...s, found: false}))});
  page.click('use-local');
  await page.settle();
  await page.advance(50);
  assert.equal(page.step, 2);
  assert.match(page.$('sources-status').textContent, /No other browser was found on this Mac/);
  assert.ok(page.$('sources').children.every(tile => tile.disabled));
  assert.ok(page.$('sources-continue').hidden);
  assert.ok(page.$('skip-import').hasAttribute('data-primary'));
});

// ---- the end ----
async function atPrivacy(options = {}, answers = {}) {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}}), getRules: {}, finish: true, ...answers}, options);
  page.window.crescentWelcome.show(7);
  await page.settle();
  assert.equal(page.step, 7);
  return page;
}

test('there is no last page: the Get started step, its summary and its Dock tip are gone, and Privacy’s button finishes', async () => {
  for (const gone of ['dock-help', 'sync-summary', 'summary-next', 'Settle in on this Mac', 'Get started', 'renderFinish']) assert.ok(!html.includes(gone) && !js.includes(gone), `${gone} is still in Welcome`);
  assert.equal(html.match(/data-step="8"/g), null);
  const page = await atPrivacy();
  const primary = page.document.querySelector('.step[data-step="7"] [data-primary]');
  assert.equal(primary.getAttribute('data-action'), 'finish');
  assert.equal(page.$('all-set').hidden, true);
});

test('finishing shows “You’re all set.” with confetti for about a second and a half, then asks the browser to close the window', async () => {
  const page = await atPrivacy();
  page.document.querySelector('.step[data-step="7"] [data-primary]').click();
  await page.settle();
  assert.ok(!page.$('all-set').hidden, 'the moment is on the screen');
  assert.equal(page.$('all-set-title').textContent, 'You’re all set.');
  assert.ok(page.$('all-set-confetti').children.length >= 20, 'confetti');
  assert.match(page.$('all-set-mark').getAttribute('src'), /^data:image\/png/);
  assert.equal(page.messages('finish').length, 0, 'nothing closes the window before the moment has had its time');
  await page.advance(1000);
  assert.equal(page.messages('finish').length, 0);
  await page.advance(600);
  assert.equal(page.messages('finish').length, 1, 'the window is asked to close (what Get started sent) after about 1.5 s');
  assert.ok(!page.$('all-set').hidden, 'the moment stays up while the window closes');
  assert.equal(page.document.activeElement, page.$('all-set-title'));
});

test('with reduced motion there is no confetti and the line stays about a second', async () => {
  const page = await atPrivacy({reducedMotion: true});
  page.document.querySelector('.step[data-step="7"] [data-primary]').click();
  await page.settle();
  assert.ok(!page.$('all-set').hidden);
  assert.equal(page.$('all-set-confetti').children.length, 0);
  assert.equal(page.$('all-set').dataset.motion, 'reduced');
  await page.advance(900);
  assert.equal(page.messages('finish').length, 0);
  await page.advance(200);
  assert.equal(page.messages('finish').length, 1);
});

test('a Mac that joined a Hub is taken to the first pull instead, and a refusal shows an error and the button again', async () => {
  let page = await atPrivacy({}, {finish: 'pull'});
  page.document.querySelector('.step[data-step="7"] [data-primary]').click();
  await page.advance(1700);
  assert.equal(page.step, 14);
  assert.ok(page.$('all-set').hidden);
  page = await atPrivacy({}, {finish: false});
  const primary = page.document.querySelector('.step[data-step="7"] [data-primary]');
  primary.click();
  await page.advance(1700);
  assert.equal(page.step, 7);
  assert.ok(page.$('all-set').hidden);
  assert.ok(!page.$('setup-finish-error').hidden);
  assert.match(page.$('setup-finish-error').textContent, /couldn’t finish setup/);
  assert.ok(!primary.disabled);
  // Back is not held: a second press tries again.
  primary.click();
  await page.advance(1700);
  assert.equal(page.messages('finish').length, 2);
});

// ---- order, progress and titles ----
test('the steps in order: Account, How will you use Crescent?, Import, Appearance, Favorites, Privacy; progress only grows along the main way', async () => {
  const titles = js.match(/const TITLES = (\[[\s\S]*?\]);/)[1];
  assert.ok(!/Settle in/.test(titles) && !/Set up your other Mac/.test(titles));
  const progress = JSON.parse(js.match(/const PROGRESS = (\[[^\]]*\]);/)[1]);
  const main = [1, 9, 15, 2, 3, 4, 5, 6, 7].map(step => progress[step]);
  for (let i = 1; i < main.length; i++) assert.ok(main[i] >= main[i - 1], `progress goes back at step ${[1, 9, 15, 2, 3, 4, 5, 6, 7][i]}`);
  assert.equal(progress[8], 0);
  assert.equal(progress[12], 0);
});

test('Back from Appearance goes to Import, from Import to “How will you use Crescent?”, and page 2 has no Back', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, local: {state: 'local'}})});
  assert.equal(page.document.querySelector('.step[data-step="9"] [data-action="back"]'), null, 'page 2 has no Back button');
  page.click('use-local');
  await page.settle();
  await page.advance(50);
  assert.equal(page.step, 2);
  page.click('skip-import');
  await page.settle();
  assert.equal(page.step, 5);
  page.document.querySelector('.step[data-step="5"] [data-action="back"]').click();
  await page.settle();
  assert.equal(page.step, 2);
  page.document.querySelector('.step[data-step="2"] [data-action="back"]').click?.();
  await page.advance(50);
  assert.equal(page.step, 9, 'there is no page between page 2 and Import for Just this Mac');
});

// ---- page 2, the owner's second round: names, a list, where the page scrolls ----
const cardOf = (page, id) => page.$('plan-cards').children.find(c => c.dataset.planCard === id);
const css = readFileSync(join(onboardingDir, 'welcome.css'), 'utf8');

test('nothing in Welcome says “Coming soon” or promises a later update: Cloud is part of this release', async () => {
  const files = [html, js, css];
  for (const text of files) assert.ok(!/coming soon|later update|not in this version|is coming|comes to Crescent Browser/i.test(text), 'a coming-soon line is left in Welcome');
  // Whatever the accounts server offers, no page says it.
  for (const cloudCheckoutAvailable of [true, false]) {
    const page = await load({accountSetup: account({lookup: {state: 'choose'}})}, {server: {cloudCheckoutAvailable}});
    await openDevices(page);
    assert.doesNotMatch(page.document.body.textContent, /coming soon|later update|not in this version/i, `cloudCheckoutAvailable ${cloudCheckoutAvailable}`);
  }
});

test('an accounts server with no hosted sync: the Cloud cards stay with a disabled button and the plain note, and a managed account is told the same idea', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})}, {server: {cloudCheckoutAvailable: false}});
  await openDevices(page);
  await slide(page, 2);
  assert.deepEqual(shownCards(page), ['free', 'cloud', 'cloud-plus']);
  for (const id of ['cloud', 'cloud-plus']) {
    const go = cardOf(page, id).querySelector('[data-plan-go]');
    assert.ok(go.disabled && !go.hidden, `${id}: a disabled button`);
    assert.equal(cardOf(page, id).querySelector('.plan-card-note').textContent, 'This accounts server doesn’t offer Crescent Cloud.');
    go.click();
    await page.settle();
    assert.equal(page.step, 9, 'a disabled button goes nowhere');
  }
  const managed = await load({accountSetup: account({lookup: {state: 'managed'}})}, {server: {cloudCheckoutAvailable: false}});
  assert.doesNotMatch(managed.$('client-message').textContent + managed.$('setup-message').textContent, /coming soon|managed hosting/i);
});

test('the choices are named Self-host (free), Cloud and Cloud Plus, on the cards and in the line that names the choice for this many devices', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  await openDevices(page);
  assert.deepEqual(['free', 'cloud', 'cloud-plus'].map(id => cardOf(page, id).querySelector('.plan-card-name').textContent), ['Self-host (free)', 'Cloud', 'Cloud Plus']);
  assert.equal(page.$('plan-status').textContent, 'For 2 devices: Self-host (free), Cloud, Cloud Plus.');
  await slide(page, 5);
  assert.equal(page.$('plan-status').textContent, 'For 5 devices: Self-host (free), Cloud Plus.');
  assert.equal(cardOf(page, 'cloud-plus').getAttribute('aria-label') ?? 'Cloud Plus', 'Cloud Plus');
  // The product keeps its own name where it is the product: the checkout and its title.
  assert.match(html, /Crescent Cloud/);
});

test('the plan cards are tall cards side by side: one row of three columns, each card a column with its button on the row’s bottom line', () => {
  const rule = name => new RegExp(`(?:^|\\n)\\s*\\${name}\\s*\\{([^}]*)\\}`).exec(css)?.[1] ?? '';
  const list = rule('.plan-cards');
  assert.match(list, /display:\s*grid/);
  assert.match(list, /grid-template-columns:\s*repeat\(3,/);
  assert.match(list, /overflow-anchor:\s*none/);
  assert.match(rule('.plan-card'), /flex-direction:\s*column/);
  assert.match(rule('.plan-card-spacer'), /flex:\s*1/);
  assert.match(html, /<div[^>]*id="plan-cards"/);
});

test('each choice has an icon beside its name: the two ways on page 2 and every plan card', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  assert.equal(page.$('use-local').querySelector('.choice-icon').dataset.icon, 'laptop');
  assert.equal(page.$('use-devices').querySelector('.choice-icon').dataset.icon, 'devices');
  page.click('use-devices');
  await page.settle();
  assert.deepEqual(['free', 'cloud', 'cloud-plus'].map(id => cardOf(page, id).querySelector('.choice-icon').dataset.icon), ['hub', 'cloud', 'cloud-plus']);
  for (const icon of ['laptop', 'devices', 'hub', 'cloud', 'cloud-plus']) assert.match(css, new RegExp(`\\.choice-icon\\[data-icon="${icon}"\\]\\s*\\{\\s*--icon:`), icon);
  // Decorative: the names say it all, so screen readers skip the icons and the titles read as before.
  assert.equal(page.$('use-local').querySelector('.choice-icon').getAttribute('aria-hidden'), 'true');
  assert.equal(page.$('use-local').querySelector('.use-title').textContent, 'Just this Mac');
});

test('opening “On several devices” scrolls it to the top of the page’s scroll area, smoothly, and only then', async () => {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}})});
  assert.deepEqual(page.scrolls, []);
  page.click('use-devices');
  await page.settle();
  assert.deepEqual(page.scrolls, [{id: 'use-devices', options: {block: 'start', behavior: 'smooth'}}]);
  // Moving the slider, or turning a card on, never scrolls the page again.
  await slide(page, 5);
  await slide(page, 3);
  assert.equal(page.scrolls.length, 1);
  // Closing it does not scroll either.
  page.click('use-devices');
  await page.settle();
  assert.equal(page.scrolls.length, 1);
  assert.ok(page.$('devices-panel').hidden);
  // Reduced motion: the jump is not animated.
  const calm = await load({accountSetup: account({lookup: {state: 'choose'}})}, {reducedMotion: true});
  calm.click('use-devices');
  await calm.settle();
  assert.deepEqual(calm.scrolls, [{id: 'use-devices', options: {block: 'start', behavior: 'auto'}}]);
});

// ---- the Hub setup on this Mac: Recovery Kit step, one download button, one way out ----
const KIT_REPLY = {state: 'recoveryKit', recoveryKitAvailable: true, canRelease: true};
const KIT_DOWNLOADED = {state: 'kitDownloaded', kitFile: 'Crescent Recovery Kit.txt', kitFolder: 'Downloads', recoveryKitAvailable: true, canRelease: true};
const KIT_CONFIRMED = {state: 'host', recoveryKitSaved: true, recoveryKitAvailable: true, canRelease: false};
const UNDO = 'I changed my mind — just use this Mac (no sync)';
const actionsSent = page => page.messages('accountSetup').map(m => m.args[0]);
test('reopened after the kit was saved: a PC goes on to Appearance, a Mac to Import, and Appearance on its own has no Back', async () => {
  const pc = await load({accountSetup: account({lookup: KIT_CONFIRMED})}, HOSTING_PC);
  assert.equal(pc.step, 5);
  assert.ok(pc.visible('look-back'));
  const mac = await load({accountSetup: account({lookup: KIT_CONFIRMED})});
  assert.equal(mac.step, 2);
  for (const options of [{hash: '#look'}, {...HOSTING_PC, hash: '#look'}]) {
    const look = await load({accountSetup: account({lookup: {state: 'choose'}})}, options);
    assert.equal(look.step, 5);
    assert.ok(look.$('look-back').hidden);
  }
});

// The Mac claims its Hub and lands on the Recovery Kit step; from then on every look at the account says the Hub is held.
async function atKit(replies = {}) {
  const page = await load({accountSetup: account({lookup: {state: 'choose'}, claim: KIT_REPLY})});
  await openDevices(page);
  cardOf(page, 'free').querySelector('[data-plan-go]').click();
  await page.settle();
  assert.equal(page.step, 10, 'the claim lands on the Recovery Kit step');
  page.answer('accountSetup', account({lookup: KIT_REPLY, downloadKit: KIT_DOWNLOADED, confirmKit: KIT_CONFIRMED, release: {state: 'choose'}, local: {state: 'local'}, showKit: KIT_DOWNLOADED, ...replies}));
  return page;
}

test('the Recovery Kit step: its title, one Download Recovery Kit button, the Wi-Fi row and the away-from-home switch, no copy button', async () => {
  for (const gone of ['kit-copy', 'Copy Recovery Kit', 'Undo Hub setup', 'Retry undo', 'Continue to Recovery Kit']) assert.ok(!html.includes(gone) && !js.includes(gone), `${gone} is still in Welcome`);
  const page = await atKit();
  assert.equal(page.$('title-10').textContent, 'Choose how your other devices sync securely.');
  const section = page.document.querySelector('.step[data-step="10"]');
  assert.deepEqual(section.querySelectorAll('.foot button').map(b => b.textContent.trim()).filter(Boolean), ['← Back', UNDO, 'Download Recovery Kit', 'Check again', 'Continue']);
  assert.equal(page.$('kit-save').textContent.trim(), 'Download Recovery Kit');
  assert.equal(page.$('kit-continue').textContent.trim(), 'Continue');
  assert.ok(page.$('kit-continue').hasAttribute('data-primary'));
  assert.equal(section.querySelectorAll('[data-icon], .icon-button').length, 0, 'no second, icon-only download button');
  assert.ok(page.$('kit-saved').hidden, 'nothing is saved yet');
  assert.ok(section.querySelector('[data-route="lan"]'), 'the Wi-Fi row stays');
  assert.match(section.textContent, /Reach this Hub away from home/);
});

test('Download Recovery Kit asks the browser to write the file and shows where it went, with Show in Finder; it does not confirm the kit or take the way out away', async () => {
  const page = await atKit();
  page.click('kit-save');
  await page.settle();
  assert.deepEqual(actionsSent(page).filter(a => ['downloadKit', 'confirmKit', 'copyKit', 'saveKit'].includes(a)), ['downloadKit']);
  assert.equal(page.step, 10);
  assert.ok(!page.$('kit-saved').hidden);
  assert.equal(page.$('kit-saved-text').textContent, 'Saved to Downloads › Crescent Recovery Kit.txt');
  assert.equal(page.$('kit-show').textContent.trim(), 'Show in Finder');
  page.click('kit-show');
  await page.settle();
  assert.equal(actionsSent(page).filter(a => a === 'showKit').length, 1);
  // Downloading is not confirming: the way out is still there, and so is Continue's own work to do.
  assert.ok(!page.$('kit-undo').hidden, 'I changed my mind stays until Continue has confirmed');
  assert.equal(page.$('kit-continue').dataset.saved, 'false');
  assert.ok(!page.$('kit-continue').disabled);
  // It is still true a poll later (the page asks the account again by itself).
  await page.advance(6000);
  assert.equal(page.step, 10);
  assert.ok(!page.$('kit-undo').hidden);
  assert.equal(page.$('kit-saved-text').textContent, 'Saved to Downloads › Crescent Recovery Kit.txt');
  // A second press writes a second file (the browser names it); the page shows the new name.
  page.answer('accountSetup', account({lookup: KIT_REPLY, downloadKit: {...KIT_DOWNLOADED, kitFile: 'Crescent Recovery Kit (2).txt'}}));
  page.click('kit-save');
  await page.settle();
  assert.equal(page.$('kit-saved-text').textContent, 'Saved to Downloads › Crescent Recovery Kit (2).txt');
});

test('Continue downloads the kit first when it was not downloaded here, then confirms it, then Import: one click', async () => {
  const page = await atKit();
  const before = actionsSent(page).length;
  page.click('kit-continue');
  await page.advance(50);
  assert.deepEqual(actionsSent(page).slice(before), ['downloadKit', 'confirmKit']);
  assert.equal(page.step, 2, 'Import');
});

test('Continue after the kit was downloaded only confirms it, then Import', async () => {
  const page = await atKit();
  page.click('kit-save');
  await page.settle();
  const before = actionsSent(page).length;
  page.click('kit-continue');
  await page.advance(50);
  assert.deepEqual(actionsSent(page).slice(before), ['confirmKit']);
  assert.equal(page.step, 2);
});

test('when the download fails, Continue stays on the step and says why, and the kit is never confirmed', async () => {
  const page = await atKit({downloadKit: {state: 'kitFileError', recoveryKitAvailable: true, canRelease: true}});
  page.click('kit-continue');
  await page.advance(50);
  assert.equal(page.step, 10);
  assert.ok(!actionsSent(page).includes('confirmKit'), 'a kit that was not written is never confirmed');
  assert.match(page.$('kit-status').textContent, /couldn’t save the Recovery Kit to your download folder/);
  assert.ok(page.$('kit-saved').hidden);
  assert.ok(!page.$('kit-undo').hidden, 'the way out is still there');
  // The button on its own says the same, and a later Continue (the folder is fine now) goes through.
  page.click('kit-save');
  await page.advance(50);
  assert.ok(!actionsSent(page).includes('confirmKit'));
  page.answer('accountSetup', account({lookup: KIT_REPLY, downloadKit: KIT_DOWNLOADED, confirmKit: KIT_CONFIRMED}));
  page.click('kit-continue');
  await page.advance(50);
  assert.equal(page.step, 2);
  assert.equal(actionsSent(page).filter(a => a === 'confirmKit').length, 1);
});

test('a kit that was written but not confirmed keeps the person on the step; the next Continue only confirms', async () => {
  const page = await atKit({confirmKit: {state: 'recoveryKit', recoveryKitAvailable: true, canRelease: true}});
  page.click('kit-continue');
  await page.advance(50);
  assert.equal(page.step, 10);
  assert.match(page.$('kit-status').textContent, /Recovery Kit file is saved/);
  assert.ok(!page.$('kit-saved').hidden);
  const before = actionsSent(page).length;
  page.answer('accountSetup', account({lookup: KIT_REPLY, confirmKit: KIT_CONFIRMED, downloadKit: KIT_DOWNLOADED}));
  page.click('kit-continue');
  await page.advance(50);
  assert.deepEqual(actionsSent(page).slice(before), ['confirmKit']);
  assert.equal(page.step, 2);
});

// ---- I changed my mind — just use this Mac (no sync) ----
for (const [where, button] of [['the Recovery Kit step', 'kit-undo'], ['the Hub choices', 'hub-undo']]) {
  test(`“${UNDO}” on ${where} gives the Hub setup back and goes straight on to Import, in one click`, async () => {
    const page = await atKit();
    if (button === 'hub-undo') {
      // The Hub that is held but waiting to start (the reservation is made, the Hub is not running): page 2 offers the same words.
      page.answer('accountSetup', account({lookup: {state: 'resumeHost', canRelease: true}, release: {state: 'choose'}, local: {state: 'local'}}));
      page.click('kit-back');
      await page.advance(50);
      page.window.crescentWelcome.show(9);
      await page.advance(6000);
      assert.equal(page.step, 9);
    }
    assert.equal(page.$(button).textContent.trim(), UNDO);
    assert.ok(!page.$(button).hidden);
    const before = actionsSent(page).length;
    page.click(button);
    await page.advance(50);
    assert.deepEqual(actionsSent(page).slice(before), ['release', 'local'], 'the existing release, then this Mac is local');
    assert.equal(page.step, 2, 'Import, with no stop on page 2 and no second question');
  });
}

test('when giving the Hub setup back fails the page says so, stays, and keeps the button for another try; a pending release says Try again', async () => {
  const page = await atKit({release: {state: 'releaseFailed', canRelease: true}});
  page.click('kit-undo');
  await page.advance(50);
  assert.equal(page.step, 9, 'the page that says what is wrong');
  assert.ok(!actionsSent(page).includes('local'), 'this Mac is not made local while the setup is still held');
  assert.equal(page.$('title-9').textContent, 'Your Hub setup needs attention.');
  assert.ok(!page.$('hub-undo').hidden);
  assert.equal(page.$('hub-undo').textContent.trim(), UNDO);
  assert.ok(!page.$('hub-retry').hidden);
  // Pending: the words on the button are Try again.
  page.answer('accountSetup', account({lookup: {state: 'releasePending', canRelease: true}, release: {state: 'releasePending', canRelease: true}}));
  page.click('hub-undo');
  await page.advance(50);
  assert.equal(page.$('hub-undo').textContent.trim(), 'Try again');
  assert.ok(!page.$('hub-undo').hidden);
  assert.equal(page.step, 9);
  // And it can be pressed again: the release is sent again, and when it works the page goes on to Import.
  page.answer('accountSetup', account({lookup: {state: 'releasePending', canRelease: true}, release: {state: 'choose'}, local: {state: 'local'}}));
  const before = actionsSent(page).length;
  page.click('hub-undo');
  await page.advance(50);
  assert.deepEqual(actionsSent(page).slice(before), ['release', 'local']);
  assert.equal(page.step, 2);
});

// ---- Back from the kit, and page 2 while this Mac holds a Hub setup that is not confirmed ----
test('Back from the Recovery Kit step goes to “How will you use Crescent?”, never to a “This Mac hosts your Hub” page', async () => {
  const page = await atKit();
  page.click('kit-back');
  await page.advance(50);
  assert.equal(page.step, 9);
  assert.equal(page.$('title-9').textContent, 'How will you use Crescent?');
  assert.ok(page.visible('use-choices'));
  assert.ok(!page.visible('hub-resume') && !page.visible('setup-host'), 'no “This Mac hosts your Hub.” page');
  assert.doesNotMatch(page.document.querySelector('.step[data-step="9"]').textContent, /Continue to Recovery Kit|This Mac hosts your Hub/);
  await page.advance(6000);
  assert.equal(page.step, 9, 'and the page’s own looking at the account does not take it back to the kit');
});

test('page 2 with an unconfirmed Hub setup: Just this Mac gives it back and goes to Import; Self-host (free) goes back to the kit with no new claim', async () => {
  const page = await atKit();
  page.click('kit-back');
  await page.advance(50);
  assert.ok(!page.$('use-local').disabled);
  // Self-host (free): the kit again, the same setup.
  await openDevices(page);
  const free = cardOf(page, 'free').querySelector('[data-plan-go]');
  assert.ok(!free.disabled);
  free.click();
  await page.advance(50);
  assert.equal(page.step, 10);
  assert.equal(actionsSent(page).filter(a => a === 'claim').length, 1, 'no second claim');
  // Just this Mac: release, then local, then Import.
  page.click('kit-back');
  await page.advance(50);
  const before = actionsSent(page).length;
  page.click('use-local');
  await page.advance(50);
  assert.deepEqual(actionsSent(page).slice(before), ['release', 'local']);
  assert.equal(page.step, 2);
});

test('a Hub setup that can no longer be given back keeps Just this Mac off and says why, and Self-host (free) carries on', async () => {
  const page = await atKit({lookup: {state: 'recoveryKit', recoveryKitAvailable: true, canRelease: false}});
  page.click('kit-back');
  await page.advance(50);
  assert.equal(page.step, 9);
  assert.ok(page.$('use-local').disabled);
  assert.match(page.$('hub-status').textContent, /already set up on this Mac/);
  await openDevices(page);
  assert.ok(!cardOf(page, 'free').querySelector('[data-plan-go]').disabled);
});

// ---- the default browser is Privacy’s first switch ----
const NOT_DEFAULT = {state: 'not-default', daysLeft: 0, detail: 'Crescent isn’t your default browser.', offer: true, waiting: false};
async function privacyWith(info, options = {}) {
  const page = await atPrivacy(options, {getDefaultBrowser: info, setDefaultBrowser: {...info, state: 'default'}});
  await page.advance(10);
  return page;
}
const finishNow = async page => {
  page.document.querySelector('.step[data-step="7"] [data-primary]').click();
  await page.advance(2000);
};

test('Privacy starts with “Make Crescent your default browser”, on; Finish asks macOS once, before the window closes', async () => {
  const page = await privacyWith(NOT_DEFAULT);
  const rules = page.document.querySelector('.step[data-step="7"] .rules');
  assert.equal(rules.children[0].id, 'default-rule', 'the first switch on the page');
  assert.ok(page.visible('default-rule'));
  assert.equal(page.$('default-label').textContent.split('Links')[0].trim(), 'Make Crescent your default browser');
  assert.equal(page.$('default-browser').getAttribute('role'), 'switch');
  assert.equal(page.$('default-browser').getAttribute('aria-checked'), 'true');
  assert.equal(page.messages('setDefaultBrowser').length, 0, 'nothing is asked while the person reads');
  await finishNow(page);
  assert.equal(page.messages('setDefaultBrowser').length, 1);
  assert.equal(page.messages('finish').length, 1);
  const order = page.sent.map(m => m.message);
  assert.ok(order.indexOf('setDefaultBrowser') < order.indexOf('finish'), 'asked before the window is closed');
});

test('with the switch off, Finish does not ask macOS to change the default browser', async () => {
  const page = await privacyWith(NOT_DEFAULT);
  page.click('default-browser');
  assert.equal(page.$('default-browser').getAttribute('aria-checked'), 'false');
  await finishNow(page);
  assert.equal(page.messages('setDefaultBrowser').length, 0);
  assert.equal(page.messages('finish').length, 1);
  // On again, off again: only the state at Finish counts.
  const other = await privacyWith(NOT_DEFAULT);
  other.click('default-browser');
  other.click('default-browser');
  assert.equal(other.$('default-browser').getAttribute('aria-checked'), 'true');
  await finishNow(other);
  assert.equal(other.messages('setDefaultBrowser').length, 1);
});

test('when Crescent is the default already, the row says so and Finish does not ask macOS', async () => {
  const page = await privacyWith({state: 'default', daysLeft: 0, detail: 'Crescent is your default browser.', offer: false, waiting: false});
  assert.ok(page.visible('default-rule'));
  assert.ok(page.$('default-browser').disabled);
  assert.equal(page.$('default-sub').textContent, 'Crescent is already your default browser.');
  await finishNow(page);
  assert.equal(page.messages('setDefaultBrowser').length, 0);
  assert.equal(page.messages('finish').length, 1);
  // The page does not lean on `offer` for this: a browser that still offers while already the default is not asked either.
  const offered = await privacyWith({state: 'default', daysLeft: 0, detail: 'Crescent is your default browser.', offer: true, waiting: false});
  await finishNow(offered);
  assert.equal(offered.messages('setDefaultBrowser').length, 0);
});

test('where the browser cannot offer it (unknown, or no offer) the row is not shown and nothing is asked', async () => {
  // (Where it can be offered the same page shows the row: the cases below are the difference.)
  assert.ok((await privacyWith(NOT_DEFAULT)).visible('default-rule'));
  for (const info of [{state: 'unknown', detail: 'Crescent Browser couldn’t check your default browser.', offer: false}, {...NOT_DEFAULT, offer: false}]) {
    const page = await privacyWith(info);
    assert.ok(!page.visible('default-rule'), JSON.stringify(info));
    await finishNow(page);
    assert.equal(page.messages('setDefaultBrowser').length, 0);
    assert.equal(page.messages('finish').length, 1);
  }
  // The browser never answering the check does not hold Finish back either.
  const silent = await atPrivacy({}, {getDefaultBrowser: undefined});
  await finishNow(silent);
  assert.equal(silent.messages('finish').length, 1);
});

test('no default-browser, Local Network or notification rows or pictures are left in Welcome', () => {
  for (const gone of ['data-scene="defaultBrowser"', 'data-scene="localNetwork"', 'data-scene="notifications"', 'ck-bell', 'ck-globe', 'localNetworkStatus', 'openLocalNetworkSettings', 'Allow notifications', 'default-browser-changed']) {
    assert.ok(!html.includes(gone) && !js.includes(gone), `${gone} is still in Welcome`);
  }
});
