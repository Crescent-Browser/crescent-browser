// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {DESKTOP_TAG, LEGACY_DESKTOP_TAG, desktopVersion, selectDesktopRelease} from '../tools/release/select-desktop-release.mjs';

const tool = join(dirname(fileURLToPath(import.meta.url)), '..', 'tools', 'release', 'select-desktop-release.mjs');

// A release as GitHub's list endpoint returns it (newest first); only the fields the choice reads matter.
const release = (tag, fields = {}) => ({tag_name: tag, name: tag, draft: false, prerelease: false, published_at: '2026-12-01T00:00:00Z', ...fields});
const pick = releases => selectDesktopRelease(releases)?.tag_name ?? null;

test('the desktop button picks the highest stable desktop-v release', () => {
  assert.equal(pick([release('desktop-v0.9.0'), release('desktop-v0.8.0')]), 'desktop-v0.9.0');
  assert.equal(pick([release('desktop-v0.8.0'), release('desktop-v0.9.0')]), 'desktop-v0.9.0', 'list order does not matter');
  assert.equal(pick([release('desktop-v0.9.0'), release('desktop-v0.10.0'), release('desktop-v0.2.0')]), 'desktop-v0.10.0', 'versions compare as numbers');
  assert.equal(pick([release('desktop-v1.0.0'), release('desktop-v0.99.99')]), 'desktop-v1.0.0');
  assert.deepEqual(selectDesktopRelease([release('desktop-v0.9.0', {assets: [{name: 'a.dmg'}]})]).assets, [{name: 'a.dmg'}], 'the release object is returned whole');
});

test('an ios-v, android-v or hub-v release published after desktop-v0.9.0 does not change the pick', () => {
  const before = [release('desktop-v0.9.0', {published_at: '2026-12-01T00:00:00Z'}), release('desktop-v0.8.0', {published_at: '2026-11-20T00:00:00Z'})];
  const chosen = selectDesktopRelease(before);
  assert.equal(chosen.tag_name, 'desktop-v0.9.0');
  for (const tag of ['ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0', 'ios-v99.0.0']) {
    const phone = release(tag, {published_at: '2026-12-15T00:00:00Z', created_at: '2026-12-15T00:00:00Z'});
    assert.equal(selectDesktopRelease([phone, ...before]), chosen, `${tag} listed first (newest first, as GitHub returns it)`);
    assert.equal(selectDesktopRelease([...before, phone]), chosen, `${tag} listed last`);
    assert.equal(selectDesktopRelease([phone]), null, `${tag} alone is not a desktop release`);
  }
  const everyPhoneRelease = ['ios-v1.0.0', 'android-v1.0.0', 'hub-v1.0.0'].map(tag => release(tag, {published_at: '2026-12-20T00:00:00Z'}));
  assert.equal(pick([...everyPhoneRelease, ...before]), 'desktop-v0.9.0');
});

test('a later release of an older line does not make the button offer a downgrade', () => {
  assert.equal(pick([release('desktop-v0.8.5', {published_at: '2026-12-30T00:00:00Z'}), release('desktop-v0.9.0', {published_at: '2026-12-01T00:00:00Z'})]), 'desktop-v0.9.0');
});

test('drafts and pre-releases are skipped', () => {
  const list = [
    release('desktop-v1.2.0', {draft: true}),
    release('desktop-v1.1.0', {prerelease: true}),
    release('desktop-v1.0.0', {draft: true, prerelease: true}),
    release('desktop-v0.9.0'),
  ];
  assert.equal(pick(list), 'desktop-v0.9.0');
  assert.equal(pick(list.slice(0, 3)), null, 'only drafts and pre-releases: nothing to offer');
  assert.equal(pick([release('desktop-v0.9.0', {draft: undefined, prerelease: null})]), 'desktop-v0.9.0', 'missing flags mean stable, as the API never omits them');
});

test('tags outside the desktop-vMAJOR.MINOR.PATCH and old browser-vMAJOR.MINOR.PATCH families are ignored', () => {
  const stray = ['v9.0.0', 'desktop-v9.0', 'desktop-v9.0.0-beta.1', 'desktop-v9.0.0+build', 'xdesktop-v9.0.0', 'Desktop-v9.0.0', 'desktop-9.0.0', 'desktop-v9.0.0 ',
    'browser-v9.0', 'browser-v9.0.0-beta.1', 'browser-v9.0.0+build', 'xbrowser-v9.0.0', 'Browser-v9.0.0', 'browser-9.0.0', 'browser-v9.0.0 ', 'desktop-browser-v9.0.0', 'browser-desktop-v9.0.0',
    'desktop-v9.01.0', 'desktop-v09.0.0', 'desktop-v9.0.100000', 'browser-v0.01.0', '', null, undefined, 7];  // leading zeros, over five digits
  assert.equal(pick([...stray.map(tag => release(tag)), release('desktop-v0.1.0')]), 'desktop-v0.1.0');
  assert.equal(pick(stray.map(tag => release(tag))), null);
  assert.equal(pick([null, undefined, {}]), null);
  assert.deepEqual(desktopVersion('desktop-v1.22.333'), [1, 22, 333]);
  assert.deepEqual(desktopVersion('browser-v1.22.333'), [1, 22, 333], 'the old name is read as history');
  assert.equal(desktopVersion('ios-v1.0.0'), null);
  assert.deepEqual(desktopVersion('desktop-v99999.0.10'), [99999, 0, 10], 'five digits and zero parts are allowed');
});

test('no release at all is no choice', () => {
  assert.equal(selectDesktopRelease([]), null);
  assert.equal(selectDesktopRelease([[], []]), null);
});

test('a paginated list (an array of pages) is read as one list', () => {
  assert.equal(pick([[release('ios-v1.0.0'), release('desktop-v0.8.0')], [release('desktop-v0.9.0')]]), 'desktop-v0.9.0');
});

test('the command line prints the chosen release, and says when there is none', () => {
  const run = input => spawnSync(process.execPath, [tool], {input, encoding: 'utf8'});
  const found = run(JSON.stringify([release('android-v1.0.0'), release('desktop-v0.9.0')]));
  assert.equal(found.status, 0, found.stderr);
  assert.equal(JSON.parse(found.stdout).tag_name, 'desktop-v0.9.0');
  const none = run(JSON.stringify([release('ios-v1.0.0')]));
  assert.equal(none.status, 1);
  assert.equal(none.stdout, '');
  assert.match(none.stderr, /no stable desktop release \(desktop-v\* or browser-v\*\)/);
  assert.equal(run('not json').status, 2);
  assert.equal(run('{"tag_name":"desktop-v1.0.0"}').status, 2, 'a single object is not a list');
});

// browser-v0.1.0 (build 1) was the first desktop release, published under the old tag name. Releases are never renamed, so
// the button reads both families and offers the highest version across them; only new releases are made under desktop-v*.
test('the old browser-v family is still a desktop release: browser-v0.1.0 is offered until a higher one is published', () => {
  assert.equal(pick([release('browser-v0.1.0')]), 'browser-v0.1.0', 'today: the first release alone');
  assert.equal(pick([release('ios-v1.0.0'), release('hub-v1.0.0'), release('android-v1.0.0'), release('browser-v0.1.0')]), 'browser-v0.1.0');
  assert.equal(selectDesktopRelease([release('browser-v0.1.0', {assets: [{name: 'Crescent-Browser-v0.1.0-macos-arm64.dmg'}]})]).assets.length, 1);
  assert.equal(pick([release('desktop-v0.1.1', {draft: true}), release('browser-v0.1.0')]), 'browser-v0.1.0', 'a waiting draft does not replace it');
  assert.equal(pick([release('desktop-v0.1.1', {prerelease: true}), release('browser-v0.1.0')]), 'browser-v0.1.0');
});

test('the highest version wins across both families: desktop-v0.1.1 beats browser-v0.1.0', () => {
  assert.equal(pick([release('desktop-v0.1.1'), release('browser-v0.1.0')]), 'desktop-v0.1.1');
  assert.equal(pick([release('browser-v0.1.0'), release('desktop-v0.1.1')]), 'desktop-v0.1.1', 'list order does not matter');
  assert.equal(pick([release('browser-v0.10.0'), release('desktop-v0.9.0')]), 'browser-v0.10.0', 'versions compare as numbers, not as names');
  assert.equal(pick([release('browser-v0.2.0'), release('desktop-v0.1.9', {published_at: '2027-01-01T00:00:00Z'})]), 'browser-v0.2.0', 'a later publication date does not matter');
  assert.equal(pick([release('desktop-v1.0.0'), release('browser-v0.9.0'), release('desktop-v0.8.0'), release('browser-v0.1.0')]), 'desktop-v1.0.0');
});

test('at the same version the desktop-v tag wins, in either order', () => {
  assert.equal(pick([release('browser-v0.1.0'), release('desktop-v0.1.0')]), 'desktop-v0.1.0');
  assert.equal(pick([release('desktop-v0.1.0'), release('browser-v0.1.0')]), 'desktop-v0.1.0');
});

test('an ios-v, android-v or hub-v release never counts, even at a higher version, next to either family', () => {
  const history = [release('browser-v0.1.0'), release('desktop-v0.1.1')];
  for (const tag of ['ios-v9.0.0', 'android-v9.0.0', 'hub-v9.0.0']) {
    assert.equal(pick([release(tag), ...history]), 'desktop-v0.1.1', tag);
    assert.equal(pick([...history, release(tag)]), 'desktop-v0.1.1', tag);
    assert.equal(pick([release(tag), release('browser-v0.1.0')]), 'browser-v0.1.0', tag);
  }
});

test('the tag shapes: exactly the new family, and exactly the old one', () => {
  assert.ok(DESKTOP_TAG.test('desktop-v0.1.1'));
  assert.ok(!DESKTOP_TAG.test('browser-v0.1.0'), 'the old name is not a new release');
  assert.ok(LEGACY_DESKTOP_TAG.test('browser-v0.1.0'));
  assert.ok(!LEGACY_DESKTOP_TAG.test('desktop-v0.1.1'));
  assert.equal(desktopVersion('desktop-v0.1.1').join('.'), '0.1.1');
  assert.equal(desktopVersion('browser-v0.1.0').join('.'), '0.1.0');
});

test('the command line reads a list with both families', () => {
  const run = input => spawnSync(process.execPath, [tool], {input, encoding: 'utf8'});
  const both = run(JSON.stringify([[release('desktop-v0.1.1'), release('ios-v1.0.0')], [release('browser-v0.1.0')]]));
  assert.equal(both.status, 0, both.stderr);
  assert.equal(JSON.parse(both.stdout).tag_name, 'desktop-v0.1.1');
  const old = run(JSON.stringify([release('ios-v1.0.0'), release('browser-v0.1.0')]));
  assert.equal(old.status, 0, old.stderr);
  assert.equal(JSON.parse(old.stdout).tag_name, 'browser-v0.1.0');
});
