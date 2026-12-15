// Copyright 2026 Crescent Authors. MIT License.
// Page-level checks of the Hub choices on the Welcome page, shared by tools/chromium-standalone-onboarding-qa.mjs (the real browser, native answers faked) and a local page
// harness (no browser build needed). The native side (cloud_account.cc) is faked by HUB_FAKE: while `qaHub.active`, it answers `accountSetup` itself, from `qaHub`.
//   - a Mac that hosted a Hub before and whose account's Hub is on another Mac: the explicit "Retire the old Hub and connect" choice and what it says (F6);
//   - the reason for every refused claim or join, each in its own words (account switch, Profiles, saved connections ...);
//   - a Hub that was brought back for the account says so once; a Hub Mac on a later step notices that its account no longer names it (F4).
// Each check takes an adapter `h`: h.page(expression), h.click(selector), h.until(read, label), h.shot(name), h.pause(ms), h.assert.
export const HUB_FAKE = `(() => {
  if (window.qaHub) return;
  const prior = chrome.send.bind(chrome);
  window.qaHub = {
    active: false, state: 'choose', conflict: '', accountHasNoHub: true, hostsHub: false, oldHub: false, reusedHub: false, retireFails: false, afterRetire: 'waiting', calls: [], retired: 0,
  };
  chrome.send = (name, args) => {
    const q = window.qaHub;
    if (name !== 'accountSetup' || !q.active) return prior(name, args);
    const action = args[1];
    q.calls.push(action);
    if (action === 'retireOldHub') {
      if (q.retireFails) q.state = 'retireFailed';
      else { q.retired++; q.oldHub = false; q.state = q.afterRetire; }
    } else if (action === 'claim' && q.claimResult) q.state = q.claimResult;
    const state = q.state;
    cr.webUIResponse(args[0], true, {
      state, ...(state === 'conflict' ? {conflict: q.conflict} : {}), accountHasNoHub: q.accountHasNoHub, hostsHub: q.hostsHub,
      oldHub: q.oldHub, reusedHub: q.reusedHub && ['host', 'initialized'].includes(state),
      canRelease: false, canReleaseStart: false, recoveryKitAvailable: false, recoveryKitSaved: state === 'host',
      hubFinished: ['host', 'initialized'].includes(state), routeAvailable: false,
    });
  };
})()`;

const text = (h, selector) => h.page(`(document.querySelector(${JSON.stringify(selector)})?.textContent ?? '').replace(/\\s+/g, ' ').trim()`);
const shown = (h, selector) => h.page(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); return !!e && !e.closest('[hidden]') && !e.hidden && !!e.getClientRects().length; })()`);
const step = h => h.page('crescentWelcome.step');
const goTo = async (h, n) => { await h.page(`document.body.dataset.ready = 'true'; crescentWelcome.show(${n})`); };
const actions = h => h.page("qaHub.calls.filter(a => a !== 'lookup')");

// Refusals that waiting cannot change: no "Check again", and a real way out (sign out and use the other account) besides continuing here.
export const REFUSALS_WITHOUT_RETRY = ['otherAccount', 'otherHub'];
// The refusals of an account that has no Hub yet (this Mac cannot host one): the only ones that may go on without multi-device sync (owner decision 2026-12-06).
export const ACCOUNTS_WITHOUT_HUB = ['otherAccount', 'leftover'];

// Every reason a claim or join can be refused has its own words. None of them is the old catch-all about "another sync relationship".
export const CONFLICT_WORDS = {
  profiles: 'More than one Profile in this browser is signed in to Crescent Cloud. Sign out of the others, then check again.',
  otherAccount: 'Another Crescent account on this browser is connected to its own Hub from this Mac. A Mac is either a Hub or connects to one, so this account can’t host a Hub on this Mac while that connection exists. Set your Hub up on your other Mac, or use this Mac without multi-device sync.',
  otherHub: 'This Mac hosts the Hub of another Crescent account on this browser. A Mac is either a Hub or connects to one, so this account can’t connect to its own Hub here while that Hub is on this Mac, and it can’t retire it. Sign out, and sign in to the account whose Hub it is.',
  relationship: 'This Mac is still set up to use another Hub of this account. Check again: if that Hub is gone, Crescent Browser removes the old connection and this Mac can host.',
  revoked: 'Your Hub Mac removed this Mac, so it no longer syncs. Everything on this Mac stays as it is, and nothing more is sent to or taken from your Hub.',
  connection: 'This Mac’s saved connection to your Hub is stopped. Check again; if it stays stopped, sign out of this account.',
  leftover: 'This Mac has leftover sync data from joining a Hub earlier, so it can’t host one. Check again, or continue without multi-device sync.',
  other: 'Crescent Browser couldn’t match this Mac with your account’s Hub. Check again, or sign out of this account.',
};

export async function checkHubRefusalReasons(h) {
  await h.page(HUB_FAKE);
  await h.page("Object.assign(qaHub, {active: true, calls: [], oldHub: false, reusedHub: false, state: 'conflict'})");
  const seen = new Set();
  for (const [reason, words] of Object.entries(CONFLICT_WORDS)) {
    await h.page(`qaHub.conflict = ${JSON.stringify(reason)}; qaHub.state = 'conflict'`);
    await goTo(h, 2);
    await goTo(h, 1);
    await h.until(async () => (await text(h, '#setup-message')) === words, 'The “' + reason + '” refusal did not say its own words');
    h.assert.ok(!words.includes('another sync relationship'), 'A refusal still uses the catch-all words');
    const noRetry = REFUSALS_WITHOUT_RETRY.includes(reason);
    const noHub = ACCOUNTS_WITHOUT_HUB.includes(reason);
    h.assert.equal(await shown(h, '#setup-continue'), noHub, reason + (noHub ? ' lost its way to continue without sync' : ' offered a way round an account that has a Hub'));
    // (2026-12-06: a Mac the Hub removed is signed out by the browser itself and signs in again to join; Welcome has no "Join your Hub again" button, whatever the refusal.)
    h.assert.equal(await shown(h, '#setup-retry'), !noRetry, reason + (noRetry ? ' offered Check again, which cannot change it' : ' lost Check again'));
    h.assert.equal(await h.page("!!document.getElementById('setup-rejoin') || !!document.getElementById('setup-rejoin-confirm')"), false, reason + ' still has the Join your Hub again button');
    // Sign out is the way out of every refusal of an account that has a Hub, and of the refusals waiting cannot change.
    const signOut = noRetry || !noHub;
    h.assert.equal(await shown(h, '#setup-signout'), signOut, reason + (signOut ? ' offered no way out but waiting' : ' offered Sign out to an account with no Hub'));
    seen.add(await text(h, '#setup-message'));
  }
  h.assert.equal(seen.size, Object.keys(CONFLICT_WORDS).length, 'Two refusals share the same words');
  // Another account's saved pairing is refused whatever this account has: with a Hub, the way out is Sign out, never "without multi-device sync".
  await h.page("qaHub.accountHasNoHub = false; qaHub.conflict = 'otherAccount'; qaHub.state = 'conflict'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await text(h, '#setup-message')) === CONFLICT_WORDS.otherAccount, 'The otherAccount words were not shown');
  h.assert.ok(!await shown(h, '#setup-continue') && await shown(h, '#setup-signout'), 'An account that has a Hub was offered a way round it');
  // The Mac that hosts the Hub is never offered Sign out, and a refused sign-out keeps Check again.
  await h.page("qaHub.accountHasNoHub = false; qaHub.hostsHub = true; qaHub.state = 'unavailable'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => await shown(h, '#setup-retry'), 'The Hub Mac lost Check again');
  h.assert.ok(!await shown(h, '#setup-signout'), 'The Hub Mac was offered Sign out');
  await h.page("qaHub.state = 'signOutBlocked'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => await shown(h, '#setup-retry'), 'A refused sign-out left the page with no way on');
  await h.page("qaHub.accountHasNoHub = true; qaHub.hostsHub = false");
  // The refusals about another account name what is in the way and what to do, and never promise a connection this browser no longer shares.
  h.assert.match(CONFLICT_WORDS.otherAccount, /Another Crescent account.*connected to its own Hub from this Mac.*either a Hub or connects to one.*Set your Hub up on your other Mac, or use this Mac without multi-device sync/);
  h.assert.match(CONFLICT_WORDS.otherHub, /hosts the Hub of another Crescent account.*can’t retire it.*Sign out, and sign in to the account whose Hub it is/);
  for (const reason of REFUSALS_WITHOUT_RETRY) {
    await h.page(`qaHub.conflict = ${JSON.stringify(reason)}; qaHub.state = 'conflict'; qaHub.calls = []`);
    await goTo(h, 2);
    await goTo(h, 1);
    await h.until(async () => (await text(h, '#setup-message')) === CONFLICT_WORDS[reason], 'The ' + reason + ' words were not shown');
    // Sign out is a real action: it reaches native as signOut and nothing else (no claim, no retire).
    await h.click('#setup-signout');
    await h.until(async () => (await h.page("qaHub.calls.includes('signOut')")), 'Sign out of this account sent nothing');
    h.assert.deepEqual((await actions(h)).filter(a => a !== 'signOut'), [], 'Sign out sent another action too');
  }
  await h.page("qaHub.conflict = 'otherAccount'; qaHub.state = 'conflict'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await text(h, '#setup-message')).startsWith('Another Crescent account on this browser'), 'The account-switch message was not shown');
  await h.shot('account-switch-kept');
  await h.page('qaHub.active = false');
}

// 2026-12-06: a Mac the Hub Mac removed is signed out by the browser (CloudAccount::CheckRemovedByHub) and told so in plain words; signing in again joins the Hub again by itself. Welcome has no
// "Join your Hub again" button and no confirmation. If the old connection cannot be set aside while joining again (the native `rejoinFailed`), Welcome says so and offers Check again, not a way
// round the Hub.
export async function checkHubRemovedMac(h) {
  await h.page(HUB_FAKE);
  await h.page("Object.assign(qaHub, {active: true, calls: [], state: 'conflict', conflict: 'revoked'})");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await text(h, '#setup-message')) === CONFLICT_WORDS.revoked, 'The removed Mac was not told in words');
  h.assert.ok(!(await text(h, '#setup-message')).includes('DEVICE_REVOKED'), 'The raw code was shown');
  h.assert.equal(await h.page("document.getElementById('setup-rejoin') === null && document.getElementById('setup-rejoin-confirm') === null && document.getElementById('setup-rejoin-yes') === null"), true, 'Join your Hub again is still on the page');
  h.assert.deepEqual(await actions(h), [], 'Looking at the page sent something');
  await h.page("Object.assign(qaHub, {calls: [], state: 'rejoinFailed'})");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await text(h, '#setup-message')).includes('couldn’t set the old connection aside, so nothing was changed'), 'A failed set-aside was not reported');
  h.assert.ok(await shown(h, '#setup-retry') && !await shown(h, '#setup-continue'), 'A failed rejoin offered a way round the Hub, or no Check again');
  await h.page('qaHub.active = false');
}

export async function checkHubOldHubChoice(h) {
  await h.page(HUB_FAKE);
  // A Mac with no reservation but with the Hub it hosted before: the Hub choices say what each choice does to it, before anything is clicked.
  await h.page("Object.assign(qaHub, {active: true, calls: [], state: 'choose', oldHub: true, reusedHub: false, retireFails: false, afterRetire: 'waiting', retired: 0})");
  await goTo(h, 9);
  await h.until(async () => (await text(h, '#setup-host-detail')).includes('Your earlier Hub is still on this Mac'), 'The Hub choices did not mention the Hub that is still on this Mac');
  h.assert.match(await text(h, '#setup-host-detail'), /reconnects that same Hub to your account.*paired phones stay.*Recovery Kit you won’t be asked for it again/);
  h.assert.match(await text(h, '#setup-other-detail'), /you’ll be asked first to retire the old one; nothing is deleted/);
  h.assert.ok(await shown(h, '#setup-host') && await shown(h, '#setup-other') && !await shown(h, '#old-hub'));
  await h.shot('hub-choices-old-hub-here');
  // Without an old Hub the plain words stay.
  await h.page("qaHub.oldHub = false");
  await h.until(async () => !(await text(h, '#setup-host-detail')).includes('earlier Hub'), 'The old-Hub words stayed after the Hub was gone', 80);
  // The account's Hub is on another Mac: joining needs the person's explicit choice. Nothing is sent but lookups until it is made.
  await h.page("Object.assign(qaHub, {state: 'oldHub', oldHub: true, calls: []})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 9 && await shown(h, '#old-hub'), 'The old-Hub choice did not appear');
  h.assert.equal(await text(h, '#title-9'), 'Your Hub is on another Mac now.');
  h.assert.ok(!await shown(h, '#setup-host') && !await shown(h, '#setup-other'), 'The Hub choices must not offer hosting while the old Hub blocks joining');
  const words = await text(h, '#old-hub');
  h.assert.match(words, /This Mac hosted a Hub before/);
  h.assert.match(words, /A Mac is either a Hub or connects to one, so the old Hub here has to be retired before this Mac can connect/);
  h.assert.match(words, /Nothing is deleted/);
  h.assert.match(words, /“Crescent Retired Hub …”/);
  h.assert.match(words, /Phones paired to the old Hub stop syncing with this Mac/);
  h.assert.match(words, /old Recovery Kit belongs to the old Hub. Your new Hub has its own/);
  h.assert.ok(!await shown(h, '#hub-cloud-preview') && !await shown(h, '#hub-lede'), 'The decision stands alone on the page');
  h.assert.equal(await text(h, '#old-hub-retire'), 'Retire the old Hub and connect');
  h.assert.ok(await shown(h, '#hub-local'), 'Without multi-device sync must stay available');
  await h.pause(300);
  h.assert.deepEqual(await actions(h), [], 'Something other than a lookup was sent before the person chose');
  await h.shot('old-hub-choice');
  // A retire that fails changes nothing and says so; the choice stays.
  await h.page("qaHub.retireFails = true");
  await h.click('#old-hub-retire');
  await h.until(async () => (await text(h, '#hub-status')).includes('couldn’t retire the old Hub, so nothing was changed'), 'A failed retire was not reported');
  h.assert.equal(await step(h), 9);
  h.assert.ok(await shown(h, '#old-hub-retire'), 'The choice must stay after a failure');
  await h.shot('old-hub-retire-failed');
  // The choice: exactly one retire, then the page goes on to connect to the other Mac's Hub.
  await h.page("qaHub.retireFails = false; qaHub.calls = []; qaHub.state = 'oldHub'");
  await h.until(async () => await shown(h, '#old-hub-retire'), 'The retire button was not offered again');
  await h.click('#old-hub-retire');
  await h.until(async () => (await step(h)) === 11, 'Retiring did not go on to connect');
  h.assert.deepEqual(await actions(h), ['retireOldHub']);
  h.assert.equal(await h.page('qaHub.retired'), 1);
  h.assert.ok(!await shown(h, '#old-hub'));
  await h.page('qaHub.active = false');
}

export async function checkHubReusedNote(h) {
  await h.page(HUB_FAKE);
  // "Use this Mac as my Hub" brought the Hub that was already here back for the account: the next step says so, once.
  await h.page("Object.assign(qaHub, {active: true, calls: [], state: 'host', oldHub: true, reusedHub: true})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 2, 'A finished Hub did not go on to Import');
  await h.until(() => shown(h, '#hub-reused-note'), 'The step after a reused Hub said nothing about it');
  h.assert.equal(await text(h, '#hub-reused-note'), 'Your earlier Personal Hub on this Mac is connected to your account again. Its Recovery Kit and paired phones are unchanged.');
  await h.shot('import-hub-reused');
  await goTo(h, 3);
  h.assert.ok(!await shown(h, '#hub-reused-note'), 'The note belongs to Import only');
  // A Hub that was new has nothing to say.
  await h.page("Object.assign(qaHub, {state: 'choose', reusedHub: false, oldHub: false})");
  await goTo(h, 1);
  await h.until(async () => (await h.page('qaHub.calls.length')) > 0 && (await step(h)) !== 2, 'A fresh lookup did not leave Import');
  await h.page("Object.assign(qaHub, {state: 'host', reusedHub: false})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 2, 'A new finished Hub did not go on to Import');
  h.assert.ok(!await shown(h, '#hub-reused-note'));
  await h.page('qaHub.active = false');
}

// F4: a Hub Mac that has moved on to a later step finds out that its account no longer names it, without being moved and without anything being done for it.
export async function checkHubLostNotice(h) {
  await h.page(HUB_FAKE);
  await h.page("Object.assign(qaHub, {active: true, calls: [], state: 'host', oldHub: true, reusedHub: false})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 2, 'The Hub Mac did not reach Import');
  h.assert.ok(!await shown(h, '#hub-lost'));
  // A check the service cannot answer says nothing.
  await h.page("qaHub.state = 'unavailable'; qaHub.calls = []");
  await h.page('crescentWelcome.watchHubNow()');
  h.assert.ok(!await shown(h, '#hub-lost'), 'An unanswered check must not raise the notice');
  // The reservation was removed.
  await h.page("qaHub.state = 'choose'; qaHub.calls = []");
  const focus = await h.page('document.activeElement?.id ?? ""');
  await h.page('crescentWelcome.watchHubNow()');
  await h.until(() => shown(h, '#hub-lost'), 'A removed reservation was not noticed on Import');
  h.assert.equal(await text(h, '#hub-lost-title'), 'Your account no longer has a Hub.');
  h.assert.match(await text(h, '#hub-lost-text'), /Hub on this Mac is still running.*nothing on this Mac is lost/);
  h.assert.equal(await step(h), 2, 'The person was moved off the step they were on');
  h.assert.equal(await h.page('document.activeElement?.id ?? ""'), focus, 'The notice took the focus');
  h.assert.ok(await shown(h, '#title-2') && await shown(h, '#sources'), 'The step under the notice must stay');
  h.assert.deepEqual(await h.page('qaHub.calls'), ['lookup'], 'The page must only look, never act');
  h.assert.equal(await text(h, '#hub-lost-dismiss'), 'Carry on without it');
  h.assert.ok(await shown(h, '#hub-lost-again'));
  await h.shot('hub-lost-notice');
  // Carry on: it goes away and stays away while nothing changes.
  await h.click('#hub-lost-dismiss');
  h.assert.ok(!await shown(h, '#hub-lost'));
  await h.page('crescentWelcome.watchHubNow()');
  await h.pause(300);
  h.assert.ok(!await shown(h, '#hub-lost'), 'A dismissed notice came back by itself');
  h.assert.equal(await step(h), 2);
  // The Hub is back (the person set it up on another path): the notice is forgotten, and a later loss raises it again.
  await h.page("qaHub.state = 'host'");
  await h.page('crescentWelcome.watchHubNow()');
  await h.pause(300);
  await h.page("qaHub.state = 'choose'");
  await h.page('crescentWelcome.watchHubNow()');
  await h.until(() => shown(h, '#hub-lost'), 'A second loss was not noticed');
  // Set it up again: the Hub choices, where "Use this Mac as my Hub" is enabled.
  await h.page('qaHub.calls = []');
  await h.click('#hub-lost-again');
  await h.until(async () => (await step(h)) === 9, 'Set up the Hub again did not open the Hub choices');
  h.assert.ok(!await shown(h, '#hub-lost'));
  await h.until(() => h.page("!document.getElementById('setup-host').disabled"), 'Use this Mac as my Hub stayed disabled');
  h.assert.match(await text(h, '#setup-host-detail'), /earlier Hub is still on this Mac/);
  h.assert.ok(!(await actions(h)).length, 'Nothing was claimed by itself');
  await h.shot('hub-lost-set-up-again');
  // Another Mac now hosts: said plainly, with nothing to set up here.
  await h.page("Object.assign(qaHub, {state: 'host', calls: []})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 2, 'The Hub Mac did not return to Import');
  await h.page("qaHub.state = 'connecting'");
  await h.page('crescentWelcome.watchHubNow()');
  await h.until(() => shown(h, '#hub-lost'), 'A Hub that moved to another Mac was not noticed');
  h.assert.equal(await text(h, '#hub-lost-title'), 'Your Hub is on another Mac now.');
  h.assert.ok(!await shown(h, '#hub-lost-again'), 'Nothing here can be set up again for a Hub that lives elsewhere');
  h.assert.equal(await text(h, '#hub-lost-dismiss'), 'OK');
  await h.shot('hub-moved-notice');
  await h.click('#hub-lost-dismiss');
  await h.page('qaHub.active = false');
}
