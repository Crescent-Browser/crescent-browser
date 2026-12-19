// Copyright 2026 Crescent Authors. MIT License.
// Page-level checks of Welcome's page 2, "How will you use Crescent?", in a real renderer. Shared by tools/chromium-onboarding-qa.mjs (the browser's own account code, against the fixture
// accounts service of tools/welcome-fake-accounts.mjs) and tools/chromium-standalone-onboarding-qa.mjs (the browser's answers faked in the page).
//   - the two ways ("Just this Mac", "On several devices"), the words under them, and what is gone with the old page (the other-Mac choice, the sync switch, "Hub" wording);
//   - the "How many devices? (computers, tablets and phones)" slider (2 to 7+) and the plan cards that fit the number: Self-host (free) always; Cloud up to 2 devices; Cloud Plus up to 6; above 6 only
//     Self-host (free), with the limit said; the cards are one list, one per row, and opening "On several devices" scrolls it to the top of the scroll area, never past it;
//   - what each plan card says, and the Cloud cards while the accounts server has no hosted sync (the same button, disabled, and "This accounts server doesn’t offer Crescent Cloud."; never "Coming soon") or "See plan →" once it has; the whole card is pressed like its button;
//   - the picture on the right follows the number of devices, and the card that is pointed at.
// Every check expects the page to be on step 9, signed in with no library yet (the browser's answer "choose"), and takes an adapter `h`:
//   h.page(expression), h.click(selector), h.until(read, label), h.pause(ms), h.assert; optional: h.key(name) (a real key press), h.mouse(x, y) (a real pointer move), h.shot(name).
export const PLAN_CARDS_BY_DEVICES = {
  2: ['free', 'cloud', 'cloud-plus'], 3: ['free', 'cloud-plus'], 4: ['free', 'cloud-plus'], 5: ['free', 'cloud-plus'], 6: ['free', 'cloud-plus'],
  7: ['free'],
};
const PLAN_NAMES = {free: 'Self-host (free)', cloud: 'Cloud', 'cloud-plus': 'Cloud Plus'};
const NOT_OFFERED = 'This accounts server doesn’t offer Crescent Cloud.';
export const FREE_TEXT = 'Syncs your devices from this Mac, over Wi\u2011Fi or your VPN.';

// A value written into a script the page runs: JSON, with the characters that could end a script or a line in it escaped too.
const literal = value => JSON.stringify(value).replace(/[<>/\u2028\u2029]/g, c => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0'));
const text = (h, selector) => h.page(`(document.querySelector(${literal(selector)})?.textContent ?? '').replace(/\\s+/g, ' ').trim()`);
const shown = (h, selector) => h.page(`(() => { const e = document.querySelector(${literal(selector)}); return !!e && !e.closest('[hidden]') && !!e.getClientRects().length; })()`);
const shownCards = h => h.page(`[...document.querySelectorAll('#plan-cards [data-plan-card]')].filter(c => !c.hidden && !!c.getClientRects().length).map(c => c.dataset.planCard)`);
const slide = (h, count) => h.page(`(() => { const r = document.getElementById('device-count'); r.value = ${literal(String(count))}; r.dispatchEvent(new Event('input', {bubbles: true})); })()`);
const deviceText = count => count >= 7 ? '7 or more devices' : `${count} devices`;
// The picture of the devices: its caption, and how many tiles it draws (this Mac or the cloud in the middle, the other devices round it, one "+" place when there are more than six).
const picture = h => h.page(`(() => ({
  title: document.getElementById('tour-title').textContent, copy: document.getElementById('tour-copy').textContent,
  tiles: document.querySelectorAll('#tour-devices rect').length, more: document.querySelectorAll('#tour-devices .tour-more').length,
  cloudMiddle: [...document.querySelectorAll('#tour-devices use')].some(u => u.getAttribute('href') === '#tour-cloud'),
  network: !document.getElementById('tour-network').hasAttribute('hidden'), laptop: !document.getElementById('tour-laptop').hidden,
  shown: !document.getElementById('sync-tour').hidden && !!document.getElementById('sync-tour').getClientRects().length,
}))()`);
// Tiles drawn for `count` devices: the middle one, and the others round it (the cloud keeps all of them; this Mac keeps one fewer), at most six, the sixth being a "+" when there are or may be more.
const tilesFor = (count, cloud) => 1 + Math.min(6, cloud ? count : count - 1);
const point = async (h, selector) => {
  // The cards are one per row, so the one pointed at may be below the fold: bring it into view first, as a person would scroll to it.
  const at = await h.page(`(() => { const e = document.querySelector(${literal(selector)}); e.scrollIntoView({block: 'nearest', behavior: 'instant'}); const r = e.getBoundingClientRect(); return {x: r.x + r.width / 2, y: r.y + r.height / 2}; })()`);
  await h.mouse(at.x, at.y);
};
async function openDevices(h) {
  if (!(await shown(h, '#devices-panel'))) await h.click('#use-devices');
  await h.until(() => shown(h, '#devices-panel'), 'The slider did not open under "On several devices"');
}
async function closeDevices(h) {
  if (await shown(h, '#devices-panel')) await h.click('#use-devices');
  await h.until(async () => !(await shown(h, '#devices-panel')), 'The slider did not close');
}

// The two ways, in words, and nothing of the old page.
export async function checkPageTwoChoices(h) {
  const {assert} = h;
  assert.equal(await h.page('crescentWelcome.step'), 9);
  await closeDevices(h);
  assert.equal(await text(h, '#title-9'), 'How will you use Crescent?');
  assert.ok(await shown(h, '#use-choices') && await shown(h, '#use-local') && await shown(h, '#use-devices'), 'The two ways are not on page 2');
  assert.ok(await h.page('!document.getElementById("use-local").disabled && !document.getElementById("use-devices").disabled'), 'A way on is disabled for a signed-in account with no library');
  assert.equal(await text(h, '#use-local .use-title'), 'Just this Mac');
  assert.equal(await text(h, '#use-local-detail'), 'Everything stays on this computer. You can add devices later in Settings.');
  assert.equal(await text(h, '#use-devices .use-title'), 'On several devices — sync pages and pins');
  assert.equal(await text(h, '#use-devices-detail'), 'Keep your Spaces, pins and Today tabs the same on your Mac, iPhone and other computers.');
  assert.ok(!/Hub/.test(await text(h, '#use-choices')), 'The two ways say "Hub"');
  // The slider waits under "On several devices".
  assert.ok(!(await shown(h, '#devices-panel')), 'The slider is open before "On several devices" was chosen');
  assert.equal(await h.page('document.getElementById("use-devices").getAttribute("aria-expanded")'), 'false');
  // What was removed with the old page.
  assert.equal(await h.page(`['setup-other', 'setup-other-detail', 'setup-continue', 'source-notice', 'other-hub-check', 'hub-cloud-preview', 'setup-host-detail'].filter(id => document.getElementById(id)).join()`), '',
    'An id of the old page is still on the page');
  assert.equal(await h.page(`document.querySelectorAll('[data-action="wait-for-hub"], [data-action="check-other-hub"], .step[data-step="8"], .step[data-step="12"]').length`), 0,
    'The other-Mac choice or the old last page is still in the page');
  assert.ok(!/Use another Mac as my Hub|Settle in|Use without multi-device sync|Where should your Hub live/.test(await h.page('document.body.textContent')), 'Words of the old page are still in the page');
  assert.equal(await h.page('document.querySelector(".step[data-step=\\"9\\"] [data-action=\\"back\\"]")'), null, 'Page 2 has a Back button');
  // The picture on the right never has tabs to press: it follows the choice, nothing else.
  assert.equal(await h.page(`document.querySelectorAll('#sync-tour button, #sync-tour [role="tab"], #sync-tour .tour-choices, #sync-tour [data-slide]').length`), 0, 'The picture still has a sync switch');
  const first = await picture(h);
  assert.ok(first.shown, 'The picture is not on page 2');
  assert.equal(first.title, 'This Mac only', 'Before anything is pointed at, the picture is this Mac only');
  assert.ok(first.laptop && !first.network);
  // Pointing at (or focusing) a way on previews it.
  await h.page('document.getElementById("use-devices").focus()');
  await h.until(async () => (await picture(h)).network, 'Focusing "On several devices" did not show the devices');
  assert.match((await picture(h)).title, /^2 devices, in step$/);
  await h.page('document.getElementById("use-local").focus()');
  await h.until(async () => (await picture(h)).title === 'This Mac only', 'Focusing "Just this Mac" did not show this Mac only');
  await h.page('document.activeElement.blur()');
}

// Where the page scrolls to: the nearest ancestor that scrolls (the left column of the window), and where "On several devices" sits in it.
const scrollState = h => h.page(`(() => {
  const option = document.getElementById('use-devices');
  let box = option.parentElement;
  while (box && !(/(auto|scroll)/.test(getComputedStyle(box).overflowY) && box.scrollHeight > box.clientHeight + 1)) box = box.parentElement;
  const top = box ? box.getBoundingClientRect().top : 0;
  const room = box ? box.scrollHeight - box.clientHeight - box.scrollTop : 0;
  return {scrolls: !!box, offset: option.getBoundingClientRect().top - top, room};
})()`);

// "On several devices" opens at the top of the scroll area (smooth scrolling; it is never scrolled past): its top is not above the area's, and when the page could still scroll it sits at the top.
export async function checkOpeningScrollsToTheTop(h) {
  const {assert} = h;
  await closeDevices(h);
  await h.page(`(() => { for (let n = document.getElementById('use-devices').parentElement; n; n = n.parentElement) n.scrollTop = 0; })()`);
  await h.click('#use-devices');
  await h.until(() => shown(h, '#devices-panel'), 'The slider did not open under "On several devices"');
  // Smooth scrolling takes a moment; wait for it to stop.
  let last = null;
  await h.until(async () => { const now = JSON.stringify(await scrollState(h)); const settled = now === last; last = now; return settled; }, 'The page did not stop scrolling');
  const now = await scrollState(h);
  assert.ok(now.offset >= -2, `The page scrolled past "On several devices" (it is ${now.offset}px above the top of the scroll area)`);
  if (now.scrolls && now.room > 4) assert.ok(now.offset <= 6, `"On several devices" is ${now.offset}px from the top of the scroll area, not at the top`);
  // Closing it, and moving the slider, do not scroll the page again.
  const before = JSON.stringify(await scrollState(h));
  try {
    for (const count of [4, 7, 2]) {
      await slide(h, count);
      await h.pause(300);
      assert.equal(JSON.stringify(await scrollState(h)), before, `Moving the slider to ${count} scrolled the page`);
    }
  } finally {
    await slide(h, 2);  // where the next check expects it
  }
}

// The slider and the plan cards that fit it.
export async function checkDeviceSlider(h) {
  const {assert} = h;
  await openDevices(h);
  assert.equal(await h.page('document.getElementById("use-devices").getAttribute("aria-expanded")'), 'true');
  assert.ok(await shown(h, '#plan-cards') && await shown(h, '#device-count'));
  assert.deepEqual(await h.page(`(() => { const r = document.getElementById('device-count'); return [r.type, r.min, r.max, r.step, r.value]; })()`), ['range', '2', '7', '1', '2']);
  assert.equal(await text(h, '#device-count-label'), 'How many devices? (computers, tablets and phones)');
  assert.equal(await h.page('document.getElementById("device-count-label").htmlFor'), 'device-count');
  assert.deepEqual(await h.page(`[...document.querySelectorAll('.devices-scale span')].map(s => s.textContent)`), ['2', '7+'], 'The scale under the slider');
  const seen = [];
  for (const [count, expected] of Object.entries(PLAN_CARDS_BY_DEVICES)) {
    await slide(h, Number(count));
    const words = deviceText(Number(count));
    await h.until(async () => (await text(h, '#device-count-text')) === words, `The slider did not say ${words}`);
    assert.equal(await h.page('document.getElementById("device-count").getAttribute("aria-valuetext")'), words);
    const cards = await shownCards(h);
    assert.deepEqual(cards, expected, `${count} devices`);
    assert.ok(cards.includes('free'), `Free is missing for ${count} devices`);
    // Above what Crescent Cloud covers, only Free is left, and the page says why.
    assert.equal(await shown(h, '#plan-limit'), expected.length === 1, `${count} devices: the limit line`);
    if (expected.length === 1) assert.equal(await text(h, '#plan-limit'), 'Crescent Cloud plans cover up to 6 devices.');
    assert.equal(await text(h, '#plan-status'), `For ${words}: ${expected.map(id => PLAN_NAMES[id]).join(', ')}.`, `${count} devices: the status line for screen readers`);
    // The picture follows the number: this Mac in the middle, the other devices round it, a "+" at 7 or more.
    const now = await picture(h);
    assert.equal(now.title, `${words}, in step`, `${count} devices: the picture's caption`);
    assert.equal(now.tiles, tilesFor(Number(count), false), `${count} devices: the picture's tiles`);
    assert.equal(now.more, Number(count) >= 7 ? 1 : 0, `${count} devices: the "+" place`);
    seen.push(count);
  }
  assert.equal(seen.length, 6);
  // The same, from the keyboard: Home, the arrow keys and End on the slider itself.
  if (h.key) {
    await h.page('document.getElementById("device-count").focus()');
    await h.key('Home');
    await h.until(async () => (await text(h, '#device-count-text')) === '2 devices', 'Home on the slider did not go to 2 devices');
    await h.key('ArrowRight');
    await h.until(async () => (await text(h, '#device-count-text')) === '3 devices', 'ArrowRight on the slider did not go to 3 devices');
    assert.deepEqual(await shownCards(h), ['free', 'cloud-plus']);
    await h.key('End');
    await h.until(async () => (await text(h, '#device-count-text')) === '7 or more devices', 'End on the slider did not go to 7 or more devices');
    assert.deepEqual(await shownCards(h), ['free']);
    await h.key('ArrowLeft');
    await h.until(async () => (await text(h, '#device-count-text')) === '6 devices', 'ArrowLeft on the slider did not go to 6 devices');
  }
  await slide(h, 2);
  // Choosing "On several devices" again closes the slider; the choice is a toggle, and the number is kept.
  await slide(h, 5);
  await h.click('#use-devices');
  await h.until(async () => !(await shown(h, '#devices-panel')), 'A second press on "On several devices" did not close the slider');
  assert.equal(await h.page('document.getElementById("use-devices").getAttribute("aria-expanded")'), 'false');
  await h.click('#use-devices');
  await h.until(() => shown(h, '#devices-panel'), 'The slider did not open again');
  assert.equal(await text(h, '#device-count-text'), '5 devices', 'The number of devices was not kept');
  await slide(h, 2);
}

// What each plan card says, and what its button does while Crescent Cloud checkout is open or not.
export async function checkPlanCards(h) {
  const {assert} = h;
  await openDevices(h);
  await slide(h, 2);
  const card = (id, selector) => `#plan-cards [data-plan-card="${id}"] ${selector}`;
  assert.deepEqual(await shownCards(h), ['free', 'cloud', 'cloud-plus']);
  for (const id of ['free', 'cloud', 'cloud-plus']) {
    assert.equal(await text(h, card(id, '.plan-card-name')), PLAN_NAMES[id]);
    assert.equal(await h.page(`document.querySelectorAll(${literal(card(id, 'button'))}).length`), 1, `${id} has one button`);
  }
  // Tall cards side by side: one row, left to right, the same width and top, each inside the list, none overlapping.
  const boxes = await h.page(`[...document.querySelectorAll('#plan-cards [data-plan-card]')].filter(c => !c.hidden).map(c => { const r = c.getBoundingClientRect(); return {id: c.dataset.planCard, left: Math.round(r.left), width: Math.round(r.width), top: Math.round(r.top), bottom: Math.round(r.bottom)}; })`);
  const list = await h.page(`(() => { const r = document.getElementById('plan-cards').getBoundingClientRect(); return {left: Math.round(r.left), width: Math.round(r.width)}; })()`);
  assert.equal(boxes.length, 3);
  for (const [i, box] of boxes.entries()) {
    assert.ok(box.left >= list.left - 1 && box.left + box.width <= list.left + list.width + 1, `${box.id}: the card is outside the list (${literal(box)} in ${literal(list)})`);
    assert.ok(box.bottom - box.top > box.width, `${box.id}: the card is not taller than it is wide (${literal(box)})`);
    if (i > 0) {
      assert.equal(box.top, boxes[i - 1].top, `${box.id}: the card is not on the same row as ${boxes[i - 1].id}`);
      assert.ok(Math.abs(box.width - boxes[i - 1].width) <= 1, `${box.id}: the cards are not the same width`);
      assert.ok(box.left >= boxes[i - 1].left + boxes[i - 1].width - 1, `${box.id}: the card is not to the right of ${boxes[i - 1].id}`);
    }
  }
  // Free: this Mac keeps your devices in sync, and its one button goes on.
  assert.equal(await text(h, card('free', '.plan-card-text')), FREE_TEXT);
  assert.equal(await text(h, card('free', '[data-plan-go]')), 'Continue free');
  assert.ok(await h.page(`!document.querySelector(${literal(card('free', '[data-plan-go]'))}).disabled`), 'Continue free is disabled');
  assert.ok(!(await shown(h, card('free', '[data-price]'))), 'Free has a price line');
  // Crescent Cloud and Cloud Plus: what they cover and what they cost.
  assert.equal(await text(h, card('cloud', '.plan-card-line')), 'Up to 2 devices · 1 GB');
  assert.equal(await text(h, card('cloud', '.plan-card-now')), '$1.99');
  assert.equal(await text(h, card('cloud', '.plan-card-per')), '/ month');
  assert.equal(await text(h, card('cloud-plus', '.plan-card-line')), 'Up to 6 devices · 25 GB');
  assert.equal(await text(h, card('cloud-plus', '.plan-card-now')), '$4.89');
  assert.equal(await text(h, card('cloud-plus', '.plan-card-was')), '$6.99');
  assert.equal(await text(h, card('cloud-plus', '.plan-card-offer')), 'Launch offer · 30% off');
  // The build says whether Crescent Cloud checkout is open (getState → cloudCheckoutAvailable). Both answers are checked: the one this build gave, then the other.
  const given = await h.page('crescentWelcome.server.cloudCheckoutAvailable === true');
  const cloudCards = async open => {
    for (const id of ['cloud', 'cloud-plus']) {
      const go = card(id, '[data-plan-go]');
      // The card and its one button are the same either way; only whether it can be pressed, and the note, change. Nothing says "Coming soon".
      assert.ok(await shown(h, card(id, '.plan-card-name')) && await shown(h, go), `${id}: the card or its button is not on the page`);
      assert.equal(await text(h, go), 'See plan →', `${id}: the button text`);
      assert.equal(await h.page(`(document.querySelector('#plan-cards [data-plan-card="${id}"]')?.textContent.match(/coming soon|later update/i) ?? null)`), null, `${id}: a coming-soon line`);
      if (!open) {
        assert.ok(await h.page(`document.querySelector(${literal(go)}).disabled`), `${id}: the button can be pressed while the accounts server has no Cloud`);
        assert.equal(await text(h, card(id, '.plan-card-note')), NOT_OFFERED, `${id}: the note`);
        // A disabled button goes nowhere, even when it is clicked or Enter is pressed on its card.
        const before = await h.page('crescentWelcome.step');
        await h.page(`document.querySelector(${literal(go)}).click()`);
        await h.page(`document.querySelector(${literal(card(id, '.plan-card-name'))}).click()`);
        await h.pause(150);
        assert.equal(await h.page('crescentWelcome.step'), before, `${id}: a press on the disabled button or its card moved the page`);
      } else {
        assert.ok(await h.page(`!document.querySelector(${literal(go)}).disabled`), `${id}: See plan is disabled`);
        assert.notEqual(await text(h, card(id, '.plan-card-note')), NOT_OFFERED, `${id}: the note says the accounts server has no Cloud`);
      }
    }
  };
  await cloudCards(given);
  for (const open of [!given, given]) {
    await h.page(`crescentWelcome.server.cloudCheckoutAvailable = ${open}; crescentWelcome.show(9)`);
    await h.until(async () => (await h.page(`document.querySelector(${literal(card('cloud', '[data-plan-go]'))}).disabled`)) === !open, `The page did not follow Cloud checkout being ${open ? 'open' : 'closed'}`);
    await openDevices(h);
    await cloudCards(open);
    // (Self-host does not depend on it.)
    assert.equal(await text(h, card('free', '[data-plan-go]')), 'Continue free');
  }
  // The picture follows the card that is pointed at: this Mac in the middle for Self-host (free), a cloud in the middle for Cloud.
  if (h.mouse) {
    await point(h, card('cloud', '.plan-card-name'));
    await h.until(async () => (await picture(h)).cloudMiddle, 'Pointing at the Cloud card did not draw a cloud');
    let now = await picture(h);
    assert.equal(now.title, '2 devices, in step');
    assert.match(now.copy, /Crescent Cloud keeps your encrypted library/);
    assert.equal(now.tiles, tilesFor(2, true), 'The cloud keeps this Mac and the other device: the cloud and two tiles');
    await point(h, card('free', '.plan-card-name'));
    await h.until(async () => !(await picture(h)).cloudMiddle, 'Pointing at the Self-host (free) card did not draw this Mac in the middle');
    now = await picture(h);
    assert.match(now.copy, /This Mac keeps your devices in sync/);
    assert.equal(now.tiles, tilesFor(2, false));
    await h.mouse(4, 35);
    await h.pause(100);
  }
}

// In the order a person meets them (each starts from page 2 as the sign-in left it, and leaves the slider open).
export const PAGE_TWO_CHECKS = [['checkPageTwoChoices', checkPageTwoChoices], ['checkOpeningScrollsToTheTop', checkOpeningScrollsToTheTop], ['checkDeviceSlider', checkDeviceSlider], ['checkPlanCards', checkPlanCards]];
