// Copyright 2026 Crescent Authors. MIT License.
// Page-level checks of the Hub choices on the Welcome page, shared by tools/chromium-standalone-onboarding-qa.mjs (the real browser, native answers faked) and a local page
// harness (no browser build needed). The native side (cloud_account.cc) is faked by HUB_FAKE: while `qaHub.active`, it answers `accountSetup` itself, from `qaHub`.
// The Hub choices are page 2, "How will you use Crescent?" (2026-12-18): "Just this Mac", or "On several devices" with its slider and plan cards (Self-host (free) claims this Mac as the Hub). There is no
// "Use another Mac as my Hub" and no "Use without multi-device sync" any more; page 1 only signs in.
//   - a Mac that hosted a Hub before and whose account's Hub is on another Mac: the explicit "Retire the old Hub and connect" choice and what it says (F6);
//   - the reason for every refused claim or join, each in its own words (account switch, Profiles, saved connections ...): an account with no Hub yet that this Mac cannot host for is answered on
//     page 2, where Just this Mac is the way on; every other refusal stays on page 1 with Check again and Sign out only;
//   - a Hub that was brought back for the account says so once; a Hub Mac on a later step notices that its account no longer names it (F4).
// Each check takes an adapter `h`: h.page(expression), h.click(selector), h.until(read, label), h.shot(name), h.pause(ms), h.assert.
export const HUB_FAKE = `(() => {
  if (window.qaHub) return;
  const prior = chrome.send.bind(chrome);
  window.qaHub = {
    active: false, state: 'choose', conflict: '', accountHasNoHub: true, hostsHub: false, signOutBlocked: false, oldHub: false, reusedHub: false, retireFails: false, afterRetire: 'waiting', calls: [], retired: 0,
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
      state, ...(state === 'conflict' ? {conflict: q.conflict} : {}), accountHasNoHub: q.accountHasNoHub, hostsHub: q.hostsHub, ...(q.signOutBlocked ? {signOutBlocked: true} : {}),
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
// Page 2's plan cards are under "On several devices": the slider is opened first (Self-host (free) is always among the cards).
const openDevices = async h => { if (!await shown(h, '#devices-panel')) await h.click('#use-devices'); await h.until(() => shown(h, '#devices-panel'), 'The slider did not open under On several devices'); };
const actions = h => h.page("qaHub.calls.filter(a => a !== 'lookup')");

// Refusals that waiting cannot change: no "Check again", and a real way out (sign out and use the other account) besides continuing here.
export const REFUSALS_WITHOUT_RETRY = ['otherAccount', 'otherHub'];
// The refusals of an account that has no Hub yet (this Mac cannot host one): the only ones that may go on with Just this Mac (owner decision 2026-12-06); they are answered on page 2.
export const ACCOUNTS_WITHOUT_HUB = ['otherAccount', 'leftover'];

// Every reason a claim or join can be refused has its own words. None of them is the old catch-all about "another sync relationship".
export const CONFLICT_WORDS = {
  profiles: 'More than one Profile in this browser is signed in to Crescent Cloud. Sign out of the others, then check again.',
  otherAccount: 'Another Crescent account on this browser is connected to its own Hub from this Mac. A Mac is either a Hub or connects to one, so this account can’t host a Hub on this Mac while that connection exists. Sign out and use the other account, or choose Just this Mac.',
  otherHub: 'This Mac hosts the Hub of another Crescent account on this browser. A Mac is either a Hub or connects to one, so this account can’t connect to its own Hub here while that Hub is on this Mac, and it can’t retire it. Sign out, and sign in to the account whose Hub it is.',
  relationship: 'This Mac is still set up to use another Hub of this account. Check again: if that Hub is gone, Crescent Browser removes the old connection and this Mac can host.',
  revoked: 'Your Hub Mac removed this Mac, so it no longer syncs. Everything on this Mac stays as it is, and nothing more is sent to or taken from your Hub.',
  connection: 'This Mac’s saved connection to your Hub is stopped. Check again; if it stays stopped, sign out of this account.',
  leftover: 'This Mac has leftover sync data from joining a Hub earlier, so it can’t host one. Check again, or choose Just this Mac.',
  other: 'Crescent Browser couldn’t match this Mac with your account’s Hub. Check again, or sign out of this account.',
};

// Where a refusal is answered: an account with no Hub yet that this Mac cannot host for goes on to page 2 ("Just this Mac" is its way on, its words are in #hub-status, Check again and Sign out
// are #hub-retry and #hub-signout); every other refusal stays on page 1 (#setup-message, #setup-retry, #setup-signout), which offers no way on without the account.
const refusalPage = reason => ACCOUNTS_WITHOUT_HUB.includes(reason) ? {step: 9, message: '#hub-status', retry: '#hub-retry', signOut: '#hub-signout'} : {step: 1, message: '#setup-message', retry: '#setup-retry', signOut: '#setup-signout'};
async function refused(h, reason, expectedWords) {
  const where = refusalPage(reason);
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === where.step && (await text(h, where.message)) === expectedWords, 'The “' + reason + '” refusal did not say its own words on page ' + (where.step === 9 ? '2' : '1'));
  return where;
}

export async function checkHubRefusalReasons(h) {
  await h.page(HUB_FAKE);
  await h.page("Object.assign(qaHub, {active: true, calls: [], oldHub: false, reusedHub: false, state: 'conflict'})");
  const seen = new Set();
  for (const [reason, words] of Object.entries(CONFLICT_WORDS)) {
    await h.page(`qaHub.conflict = ${JSON.stringify(reason)}; qaHub.state = 'conflict'`);
    const where = await refused(h, reason, words);
    h.assert.ok(!words.includes('another sync relationship'), 'A refusal still uses the catch-all words');
    const noRetry = REFUSALS_WITHOUT_RETRY.includes(reason);
    const noHub = ACCOUNTS_WITHOUT_HUB.includes(reason);
    // Page 1 has no way on without the account, whatever the refusal: the old exit is gone from the page.
    h.assert.equal(await h.page("!!document.getElementById('setup-continue')"), false, reason + ' still has the old way round the account');
    // An account with no Hub yet is asked on page 2, where Just this Mac is the way on and several devices is not offered (this Mac cannot host); the others have no way on at all.
    h.assert.equal(await shown(h, '#use-local'), noHub, reason + (noHub ? ' lost Just this Mac' : ' offered a way round an account that has a Hub'));
    h.assert.equal(await shown(h, '#use-devices'), false, reason + ' offered several devices where this Mac cannot host a Hub');
    h.assert.equal(await shown(h, where.retry), !noRetry, reason + (noRetry ? ' offered Check again, which cannot change it' : ' lost Check again'));
    // (2026-12-06: a Mac the Hub removed is signed out by the browser itself and signs in again to join; Welcome has no "Join your Hub again" button, whatever the refusal.)
    h.assert.equal(await h.page("!!document.getElementById('setup-rejoin') || !!document.getElementById('setup-rejoin-confirm')"), false, reason + ' still has the Join your Hub again button');
    // Sign out is the way out of every refusal of an account that has a Hub, and of the refusals waiting cannot change; an account with no Hub has it beside Just this Mac.
    h.assert.equal(await shown(h, where.signOut), true, reason + ' offered no way out but waiting');
    seen.add(await text(h, where.message));
  }
  h.assert.equal(seen.size, Object.keys(CONFLICT_WORDS).length, 'Two refusals share the same words');
  // Another account's saved pairing is refused whatever this account has: with a Hub, the way out is Sign out, never Just this Mac (the account's own library is elsewhere).
  await h.page("qaHub.accountHasNoHub = false; qaHub.conflict = 'otherAccount'; qaHub.state = 'conflict'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 1 && (await text(h, '#setup-message')) === CONFLICT_WORDS.otherAccount, 'The otherAccount words were not shown on page 1 for an account that has a Hub');
  h.assert.ok(!await shown(h, '#use-local') && !await shown(h, '#setup-continue') && await shown(h, '#setup-signout'), 'An account that has a Hub was offered a way round it');
  // The Mac that hosts the Hub keeps Sign out while the browser allows it (a second Profile of the account may sign out, the other keeps the Hub). Only the browser's own refusal (signOutBlocked: the
  // last Profile signed in to the account that hosts this Mac's Hub) takes Sign out away, and then Check again stays.
  await h.page("qaHub.accountHasNoHub = false; qaHub.hostsHub = true; qaHub.signOutBlocked = false; qaHub.state = 'unavailable'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => await shown(h, '#setup-retry'), 'The Hub Mac lost Check again');
  h.assert.ok(await shown(h, '#setup-signout'), 'A Hub Mac whose sign out the browser allows lost Sign out');
  await h.page("qaHub.signOutBlocked = true; qaHub.state = 'signOutBlocked'");
  await goTo(h, 2);
  await goTo(h, 1);
  await h.until(async () => await shown(h, '#setup-retry'), 'A refused sign-out left the page with no way on');
  h.assert.ok(!await shown(h, '#setup-signout'), 'The Hub Mac was offered Sign out although the browser refused it');
  h.assert.match(await text(h, '#setup-message'), /This computer is your Hub, so it stays signed in/);
  await h.page("qaHub.accountHasNoHub = true; qaHub.hostsHub = false; qaHub.signOutBlocked = false");
  // The refusals about another account name what is in the way and what to do, and never promise a connection this browser no longer shares.
  h.assert.match(CONFLICT_WORDS.otherAccount, /Another Crescent account.*connected to its own Hub from this Mac.*either a Hub or connects to one.*Sign out and use the other account, or choose Just this Mac/);
  h.assert.match(CONFLICT_WORDS.leftover, /leftover sync data.*can’t host one.*Check again, or choose Just this Mac/);
  h.assert.match(CONFLICT_WORDS.otherHub, /hosts the Hub of another Crescent account.*can’t retire it.*Sign out, and sign in to the account whose Hub it is/);
  for (const reason of REFUSALS_WITHOUT_RETRY) {
    await h.page(`qaHub.conflict = ${JSON.stringify(reason)}; qaHub.state = 'conflict'; qaHub.calls = []`);
    const where = await refused(h, reason, CONFLICT_WORDS[reason]);
    // Sign out is a real action: it reaches native as signOut and nothing else (no claim, no retire).
    await h.click(where.signOut);
    await h.until(async () => (await h.page("qaHub.calls.includes('signOut')")), 'Sign out of this account sent nothing');
    h.assert.deepEqual((await actions(h)).filter(a => a !== 'signOut'), [], 'Sign out sent another action too');
  }
  // Just this Mac, from a refusal of an account that has no Hub yet: it leaves page 2 for Import at once (no checklist page between) and sends nothing but the lookup before it (no claim, no retire).
  for (const reason of ACCOUNTS_WITHOUT_HUB) {
    await h.page(`qaHub.conflict = ${JSON.stringify(reason)}; qaHub.state = 'conflict'; qaHub.calls = []`);
    await refused(h, reason, CONFLICT_WORDS[reason]);
    await h.click('#use-local');
    await h.until(async () => (await step(h)) === 2, 'Just this Mac did not leave the refusal for Import (' + reason + ')');
    h.assert.deepEqual(await actions(h), [], 'Just this Mac sent something to the account (' + reason + ')');
    // ...and it stays on Import, as on every other way through, never back to the refusal.
    await h.pause(300);
    h.assert.equal(await step(h), 2, 'The page went back from Import after Just this Mac (' + reason + ')');
  }
  await h.page("qaHub.conflict = 'otherAccount'; qaHub.state = 'conflict'");
  await refused(h, 'otherAccount', CONFLICT_WORDS.otherAccount);
  h.assert.ok((await text(h, '#hub-status')).startsWith('Another Crescent account on this browser'), 'The account-switch message was not shown');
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
  h.assert.ok(await shown(h, '#setup-retry') && !await h.page("!!document.getElementById('setup-continue')") && !await shown(h, '#use-local'), 'A failed rejoin offered a way round the Hub, or no Check again');
  await h.page('qaHub.active = false');
}

export async function checkHubOldHubChoice(h) {
  await h.page(HUB_FAKE);
  // A Mac with no reservation but with the Hub it hosted before: page 2 says, under Self-host (free), what continuing free does to it, before anything is clicked.
  await h.page("Object.assign(qaHub, {active: true, calls: [], state: 'choose', oldHub: true, reusedHub: false, retireFails: false, afterRetire: 'waiting', retired: 0})");
  await goTo(h, 9);
  await h.until(async () => (await text(h, '[data-plan-card="free"] .plan-card-note')).includes('Your earlier Hub is still on this Mac'), 'The plan cards did not mention the Hub that is still on this Mac');
  await openDevices(h);
  h.assert.match(await text(h, '[data-plan-card="free"] .plan-card-note'), /reconnects that same Hub to your account.*paired phones stay.*Recovery Kit you won’t be asked for it again/);
  h.assert.equal(await h.page("!!document.getElementById('setup-other') || !!document.getElementById('setup-other-detail')"), false, 'The other-Mac choice is back');
  h.assert.ok(await shown(h, '#use-local') && await shown(h, '#use-devices') && await shown(h, '[data-plan-card="free"] [data-plan-go]') && !await shown(h, '#old-hub') && !await shown(h, '#setup-host'));
  h.assert.equal(await text(h, '[data-plan-card="free"] [data-plan-go]'), 'Continue free');
  await h.shot('hub-choices-old-hub-here');
  // Without an old Hub the plain words stay.
  await h.page("qaHub.oldHub = false");
  await h.until(async () => !(await text(h, '[data-plan-card="free"] .plan-card-note')).includes('earlier Hub'), 'The old-Hub words stayed after the Hub was gone');
  // The account's Hub is on another Mac: joining needs the person's explicit choice. Nothing is sent but lookups until it is made.
  await h.page("Object.assign(qaHub, {state: 'oldHub', oldHub: true, calls: []})");
  await goTo(h, 1);
  await h.until(async () => (await step(h)) === 9 && await shown(h, '#old-hub'), 'The old-Hub choice did not appear');
  h.assert.equal(await text(h, '#title-9'), 'Your Hub is on another Mac now.');
  h.assert.ok(!await shown(h, '#setup-host') && !await shown(h, '#use-choices') && !await shown(h, '#plan-cards'), 'The Hub choices must not offer hosting while the old Hub blocks joining');
  const words = await text(h, '#old-hub');
  h.assert.match(words, /This Mac hosted a Hub before/);
  h.assert.match(words, /A Mac is either a Hub or connects to one, so the old Hub here has to be retired before this Mac can connect/);
  h.assert.match(words, /Nothing is deleted/);
  h.assert.match(words, /“Crescent Retired Hub …”/);
  h.assert.match(words, /Phones paired to the old Hub stop syncing with this Mac/);
  h.assert.match(words, /old Recovery Kit belongs to the old Hub. Your new Hub has its own/);
  h.assert.ok(!await shown(h, '#use-choices') && !await shown(h, '#devices-panel'), 'The decision stands alone on the page');
  h.assert.equal(await text(h, '#old-hub-retire'), 'Retire the old Hub and connect');
  h.assert.ok(await shown(h, '#hub-local'), 'Just this Mac must stay available');
  h.assert.equal(await text(h, '#hub-local'), 'Use just this Mac');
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
  // Set it up again: page 2, where Continue free (this Mac as the Hub) is enabled and says the earlier Hub is still here.
  await h.page('qaHub.calls = []');
  await h.click('#hub-lost-again');
  await h.until(async () => (await step(h)) === 9, 'Set up the Hub again did not open page 2');
  h.assert.ok(!await shown(h, '#hub-lost'));
  await h.until(() => h.page("!document.getElementById('plan-go-free').disabled"), 'Continue free stayed disabled');
  h.assert.match(await text(h, '[data-plan-card="free"] .plan-card-note'), /earlier Hub is still on this Mac/);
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
