// Copyright 2026 Crescent Authors. MIT License.
// Owner decision 2026-12-06 (docs/design/mac-to-mac-sync.md, section 16): every Crescent signed in to an account that has a Hub is on that Hub. These checks read the sources that cannot be built here
// (Welcome's page, Settings, the account code) and the one set of words they share with the pure rules in mac_sync_policy.h, so that the choices that were removed do not come back and the words stay the same
// in Welcome, Settings and the policy that mac_sync_smoke checks.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {macWords} from './helpers/mac_words.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', 'chromium', 'crescent');
// A Windows checkout has CRLF line endings; the patterns below are written for LF.
const read = file => macWords(readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n'));
const html = read('onboarding/welcome.html');
const js = read('onboarding/welcome.js');
const settings = read('settings_view.cc');
const account = read('cloud_account.cc');
const accountHeader = read('cloud_account.h');
const policy = read('mac_sync_policy.h');
const onboardingUi = read('onboarding_ui.cc');

// The text of a C++ string constant `inline constexpr std::string_view <name> =\n "…";`
function cppConstant(source, name) {
  const match = source.match(new RegExp(`${name}\\s*=\\s*((?:\\s*"(?:[^"\\\\]|\\\\.)*")+);`));
  assert.ok(match, `${name} not found`);
  return [...match[1].matchAll(/"((?:[^"\\]|\\.)*)"/g)].map(m => JSON.parse(`"${m[1]}"`)).join('');
}
const jsText = (source, key) => {
  const match = source.match(new RegExp(`\\b${key}: '((?:[^'\\\\]|\\\\.)*)'`));
  assert.ok(match, `${key} not found in welcome.js`);
  return match[1].replace(/\\'/g, "'");
};

test('a Mac joining an account that has a Hub has no way on without it and no stopped state', () => {
  for (const gone of ['client-local', 'client-connect', 'client-local-hint', 'setup-rejoin']) {
    assert.ok(!html.includes(gone) && !js.includes(gone), `${gone} is still in Welcome`);
  }
  for (const gone of ['skipJoin', 'resumeJoin', "'stopped'", 'renderStopped', 'Syncing is stopped on this Mac']) {
    assert.ok(!js.includes(gone), `${gone} is still in welcome.js`);
  }
  assert.ok(!onboardingUi.includes('skipJoin') && !account.includes('skipJoin'), 'skipJoin is still accepted natively');
  // The other way forward is signing out; the account without a Hub keeps its own choice.
  assert.match(html, /id="client-signout"[^>]*data-action="sign-out"[^>]*>Sign out of this account</);
  // Page 1 only signs in: no way on without the account is offered there. Just this Mac is a choice on page 2 (and on the Hub start page, which it always leaves).
  assert.ok(!html.includes('Use without multi-device sync') && !js.includes('Use without multi-device sync'), 'the old local-only wording is still in Welcome');
  assert.match(html, /id="hub-local"[^>]*>Use just this Mac</);
  assert.match(html, /id="hub-start-local"[^>]*>Use just this Mac</);
  assert.match(html, /id="use-local"[^>]*data-action="browse-local"/);
});

test('a joined Mac has no Stop syncing this Mac and no JoinPaused', () => {
  assert.ok(!settings.includes('Stop syncing this Mac') && !settings.includes('Connect to your Hub'), 'Settings still offers Stop or Connect');
  for (const gone of [/\bJoinPaused\(/, /StopSyncingThisMac/, /\bResumeJoin\(/, /ActionResumesStoppedJoin/]) {
    for (const [name, source] of Object.entries({account, accountHeader, settings, policy})) assert.ok(!gone.test(source), `${gone} is still in ${name}`);
  }
  assert.ok(!read('mac_sync.h').includes('StopSyncing(Profile') && !read('desktop_sync_join.h').includes('Pause()'), 'a signed-in Mac can still be paused');
});

test('a removed Mac is signed out and told in the owner\'s words; Welcome has no Join your Hub again', () => {
  const told = 'Your Hub Mac signed this Mac out. Everything on this Mac stays here. Sign in again to rejoin your Hub.';
  assert.equal(cppConstant(policy, 'kSignedOutByHubText'), told);
  assert.ok(!html.includes('Join your Hub again') && !js.includes("'rejoin'") && !js.includes('rejoin-confirm'), 'Welcome still has the rejoin button');
  assert.ok(!settings.includes('Join your Hub again') && !policy.includes('kRejoinConfirmText'), 'Settings or the policy still has the rejoin confirmation');
  assert.match(account, /case crescent::mac_sync::RemovedMacStep::kSignOutAndTell/);
  assert.match(account, /case crescent::mac_sync::RemovedMacStep::kRejoin/);
  // The words Welcome shows for the few seconds before the sign-out are the policy's.
  assert.equal(jsText(js, 'revoked'), cppConstant(policy, 'kRemovedByHubText'));
});

test('the Hub Mac does not sign out while it hosts, in the same words everywhere', () => {
  const words = 'This computer is your Hub, so it stays signed in: your other devices sync through it. To sign out, first make another computer your Hub in its Settings › Account.';
  assert.equal(cppConstant(policy, 'kHubMacSignOutBlockedText'), words);
  assert.equal(jsText(js, 'signOutBlocked'), words);
  assert.match(account, /MaySignOut\(HostsHubHere\(\)/);
  assert.match(settings, /SignOutBlockedText\(\)/);
});

test('a rejoin keeps the old Profile links and links them again by ID', () => {
  const join = read('desktop_sync_join.cc');
  const mac = read('mac_sync.cc');
  assert.match(join, /service->Links\(\)/, 'the old links are not read before the pairing is set aside');
  assert.match(join, /mac_sync::kRelinkFile/);
  assert.match(mac, /JudgeRelinks\(read\.relink/);
  assert.match(mac, /kRelinkFile/);
  // by ID only: nothing in the relink path reads a Profile name.
  const relink = mac.slice(mac.indexOf('// A rejoin: the links the old pairing held'), mac.indexOf('notices_loaded_ = true;'));
  assert.ok(relink.length > 200 && !/GetLocalProfileName|\.name\b|LocalProfileName/.test(relink), 'the relink path looks at names');
});

// ---- The Hub Mac has no Turn Off (owner decision 2026-12-06, design 16) ----
const phoneSync = read('phone_sync.cc');
const phoneSyncHeader = read('phone_sync.h');
const accountPolicy = read('cloud_account_policy.h');

test('the Hub Mac\'s Phone sync card has no Turn Off: every Turn Off button is behind the one rule', () => {
  const lines = settings.split('\n');
  const turnOffButtons = lines.map((text, i) => ({text, n: i + 1})).filter(({text}) => text.includes('PhoneSync::TurnOff'));
  assert.ok(turnOffButtons.length >= 3, 'the running, error and Recovery Kit cards each still have a Turn Off for a Mac with no account\'s Hub');
  for (const {text, n} of turnOffButtons) {
    // Either the line is the guarded branch itself, or it is the one that follows an `if (!OffersPhoneSyncTurnOff())`-style test. The cards are written as `if (Offers…) <with Turn Off> else <without>`.
    assert.ok(text.includes('OffersPhoneSyncTurnOff()'), `settings_view.cc:${n} offers Turn Off without asking OffersPhoneSyncTurnOff()`);
  }
  // The running card says it is on, as a status, when there is no button.
  assert.match(settings, /else Note\(card, u"Phone sync is on"\);/);
  // The error card keeps Try Again for the Hub Mac.
  assert.match(settings, /else buttons\(\{\{u"Try Again", call\(&phone_sync::PhoneSync::TurnOn\)\}\}\);/);
  // The rule: not on a Mac that hosts the signed-in account's Hub, and not while Local State names an account as the owner of the Hub here.
  assert.match(settings, /bool OffersPhoneSyncTurnOff\(\) const[\s\S]*?HostsHubHere\(\)[\s\S]*?OffersTurnOff\(hosts_hub_here, [^;]*kHubOwnerPref/);
  assert.match(policy, /inline bool OffersTurnOff\(bool hosts_hub_here, bool hub_owner_here\) \{ return !hosts_hub_here && !hub_owner_here; \}/);
  // No other entry: nothing but Settings calls PhoneSync::TurnOff, and the method itself refuses for an account's Hub.
  for (const file of ['onboarding_ui.cc', 'cloud_account.cc', 'mac_sync.cc', 'desktop_sync_join.cc', 'command_bar.cc', 'settings_services.cc']) {
    assert.ok(!/PhoneSync::(Get\(\)->)?TurnOff|phone_sync::PhoneSync::Get\(\)->TurnOff/.test(read(file)), `${file} turns phone sync off`);
  }
  const turnOff = phoneSync.slice(phoneSync.indexOf('void PhoneSync::TurnOff()'), phoneSync.indexOf('void PhoneSync::ParkUnfinishedHost'));
  assert.match(turnOff, /OffersTurnOff\(\/\*hosts_hub_here=\*\/false, .*kHubOwnerPref/);
  assert.ok(turnOff.indexOf('return;') < turnOff.indexOf('StopHost('), 'TurnOff must refuse before it stops the Hub');
  // Undo Hub setup and retiring an old Hub still stop the Hub through their own paths.
  assert.match(phoneSync, /void PhoneSync::ParkUnfinishedHost/);
  assert.match(phoneSync, /void PhoneSync::RetireHub/);
  assert.match(phoneSync, /void PhoneSync::StopHost\(/);
});

test('a Hub that an earlier build turned off starts again at launch', () => {
  assert.match(policy, /inline bool StartsHubAtLaunch\(bool enabled_mark, bool hub_owner_here, bool vault_on_disk\) \{ return enabled_mark \|\| \(hub_owner_here && vault_on_disk\); \}/);
  const start = phoneSync.slice(phoneSync.indexOf('void PhoneSync::StartIfEnabled()'), phoneSync.indexOf('void PhoneSync::TurnOn()'));
  assert.match(start, /StartsHubAtLaunch\(/);
  assert.match(start, /kHubOwnerPref/);
  assert.match(start, /kVaultFile/);
  // The start of a resumed Hub writes the mark again, as a Turn On does. It is made at launch, with nobody waiting, so it asks the Keychain nothing of its own (keychain_retry_policy.h).
  assert.match(start, /Begin\(\/\*turned_on_by_person=\*\/\*start == Start::kResume, keychain_retry::Ask::kQuietly\)/);
  assert.match(phoneSync, /constexpr char kVaultFile\[\] = "hub\.sqlite";/);
});

// ---- Apple, Google and Microsoft sign-in in Settings > Account (owner request 2026-12-06) ----
// The C++ string literals of an `if (result == "key") return "text";` chain, by key.
function resultTexts(source) {
  const body = source.slice(source.indexOf('SocialResultText('));
  const out = {};
  for (const m of body.matchAll(/result == "(\w+)"\) return (?:\{\}|"((?:[^"\\]|\\.)*)");/g)) out[m[1]] = m[2] === undefined ? '' : JSON.parse(`"${m[2]}"`);
  out.__default = JSON.parse(`"${body.match(/return "((?:[^"\\]|\\.)*)";\n\}/)[1]}"`);
  return out;
}
const welcomeSocialMessages = () => {
  const block = js.slice(js.indexOf('const socialMessages = {'), js.indexOf('};', js.indexOf('const socialMessages = {')));
  const emailBlock = js.slice(js.indexOf('const emailMessages = {'), js.indexOf('};', js.indexOf('const emailMessages = {')));
  const email = Object.fromEntries([...emailBlock.matchAll(/(\w+): '((?:[^'\\]|\\.)*)'/g)].map(m => [m[1], m[2]]));
  const out = {};
  for (const m of block.matchAll(/(\w+): (?:'((?:[^'\\]|\\.)*)'|emailMessages\.(\w+))/g)) out[m[1]] = m[2] ?? email[m[3]];
  return out;
};

test('Settings has the three provider buttons, in Welcome\'s order and words, wired to the same native sign-in', () => {
  // Same providers, same order, same labels as Welcome's page.
  const order = [...html.matchAll(/data-social-provider="(\w+)"[^>]*><img[^>]*>Continue with (\w+)</g)].map(m => [m[1], m[2]]);
  assert.deepEqual(order, [['apple', 'Apple'], ['google', 'Google'], ['microsoft', 'Microsoft']]);
  assert.match(accountPolicy, /kSocialProviderOrder = \{"apple", "google", "microsoft"\}/);
  for (const [id, name] of order) assert.match(accountPolicy, new RegExp(`provider == "${id}"\\) return "${name}";`));
  assert.match(accountPolicy, /return "Continue with " \+ std::string\(SocialProviderName\(provider\)\);/);
  // Settings shows the providers the account service offers (a refreshed list), and rebuilds when the list changes (its subscription to the account).
  assert.match(settings, /void SignedOutOptions\(views::View\* card, cloud::CloudAccount\* account\)/);
  assert.match(settings, /account->RefreshSocialProviders\(\);/);
  assert.match(settings, /OrderedSocialProviders\(account->SocialProviders\(\)\)/);
  assert.match(settings, /SocialButtonText\(provider\)/);
  // The same native sign-in as Welcome: CloudAccount::SocialAuth, with the same cancel.
  assert.match(onboardingUi, /account->SocialAuth\(\s*\*provider, contents,/);
  assert.match(settings, /account->SocialAuth\(provider, contents,/);
  assert.match(settings, /account->CancelSocialAuth\(\)/);
  assert.match(settings, /kSocialCancelText/);
});

test('the Settings sign-in uses the words of Welcome\'s sign-in', () => {
  const messages = welcomeSocialMessages();
  const mine = resultTexts(accountPolicy);
  for (const key of ['cancelled', 'unverified', 'expired', 'unavailable', 'browserOpenFailed', 'busy', 'offline', 'rateLimited']) {
    assert.ok(messages[key], `welcome.js has no ${key}`);
    assert.equal(mine[key], messages[key], `the words for "${key}" differ between Welcome and Settings`);
  }
  assert.equal(mine.__default, messages.failed);
  assert.equal(mine.signedIn, '');
  assert.match(html, /<button type="button" class="btn btn-quiet" id="setup-cancel-social" hidden>Cancel sign-in<\/button>/);
  assert.equal(cppConstant(accountPolicy, 'kSocialCancelText'), 'Cancel sign-in');
  assert.equal(cppConstant(accountPolicy, 'kEmailSignInText'), 'Sign in with email');
  // Progress: "Finish signing in with Google in the window that opens." and, once open, "… in Little Crescent."
  assert.match(js, /`Finish signing in with \$\{providerNames\[provider\]\} in the window that opens\.`/);
  assert.match(accountPolicy, /"Finish signing in with " \+ std::string\(SocialProviderName\(provider\)\) \+ " in the window that opens\."/);
  assert.match(js, /`Finish signing in with \$\{provider\} in \$\{browser\}\.`/);
  assert.match(accountPolicy, /"Finish signing in with " \+ std::string\(SocialProviderName\(provider\)\) \+ " in " \+ browser \+ "\."/);
  assert.match(js, /`Check \$\{browser\} for the \$\{provider\} sign-in window\. If it didn’t open, cancel and try again\.`/);
  assert.match(accountPolicy, /"Check " \+ browser \+ " for the " \+ std::string\(SocialProviderName\(provider\)\) \+ " sign-in window\. If it didn’t open, cancel and try again\."/);
  // The browser names are the ones onboarding_ui.cc tells Welcome.
  for (const name of ['Little Crescent', 'Little Arc', 'your default browser']) {
    assert.ok(onboardingUi.includes(`"social-browser-opened", "${name}"`) && accountPolicy.includes(`browser = "${name}"`), `${name} differs`);
  }
});

test('the Settings sign-in is this Profile\'s own: its account, its window\'s page, and the notices stay', () => {
  const start = settings.slice(settings.indexOf('void StartSocialSignIn('), settings.indexOf('void SocialBrowserOpened('));
  // The account of the window's own Profile (never another Profile's), started from that window's page (CloudAccount::SocialAuth refuses a page of another Profile).
  assert.match(start, /CloudAccount::ForProfile\(browser_->GetProfile\(\)\)/);
  assert.match(start, /browser_->GetTabStripModel\(\)->GetActiveWebContents\(\)/);
  assert.match(account, /initiating_contents->GetBrowserContext\(\) != profile_\.get\(\)/);
  // …and the Little Crescent window it opens is made in that account's Profile.
  assert.match(account, /social_attempt_->loopback->OpenBrowser\(profile_,/);
  assert.match(read('cloud_social_auth_mac.mm'), /OpenQuickWindowForSignIn\(profile, authorization_url\)/);
  assert.match(read('quick_window.cc'), /BrowserWindowCreateParams params\(BrowserWindowInterface::TYPE_POPUP, \*profile,/);
  // A view that goes ends its sign-in; a second Settings window cannot cancel another's.
  assert.match(settings, /if \(!social_provider_\.empty\(\)\) \{\s*weak_\.InvalidateWeakPtrs\(\);/);
  assert.match(settings, /if \(social_provider_\.empty\(\) \|\| social_cancelling_ \|\| !browser_\) return;/);
  // The card keeps the notice (the Hub Mac signed this Mac out; a sign-in error) above the options, the email button, and the added-Profile and Phone sync lines.
  const card = settings.slice(settings.indexOf('case Kind::kSignedOut:'), settings.indexOf('case Kind::kSignedIn:', settings.indexOf('case Kind::kSignedOut:')));
  assert.ok(card.indexOf('if (!state.message.empty())') < card.indexOf('SignedOutOptions(card, account)'), 'the notice must come before the options');
  assert.match(card, /AccountLineFor\(browser_->GetProfile\(\)\)/);
  assert.match(account, /view\.message = base::UTF8ToUTF16\(std::string\(crescent::mac_sync::kSignedOutByHubText\)\)/);
  assert.match(settings, /ShowCrescentWelcome\(browser\.get\(\)\);\s*\}, browser_\)\);/);  // Sign in with email still opens Welcome
  assert.match(settings, /This Mac is connected to a Hub on another Mac, so it doesn’t host phone sync\./);
});
