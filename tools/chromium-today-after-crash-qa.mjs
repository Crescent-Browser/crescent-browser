// Live check: the open (Today) tabs of every Profile come back after the browser is killed, as they do after it
// is quit: each once, in its Space, in its order. Four Profiles, five Spaces, visited from one window as with
// Ctrl+1 to 9, so each Profile's window takes the place of the one before it. The cases:
//   a  every Space visited, then a kill while the person goes on switching
//   b  one Profile's window closed (Close Window, and Cmd+W on the last tab), the others open, then a kill
//   c  every window closed, the app still running, then a kill
//   d  a kill while the start is still bringing the tabs back, and a second one soon after the next start
//   e  the same with a quit instead of a kill (what the others are measured against)
//   f  what must not come back: tabs closed, archived and cleared by the person before the kill, and a private window;
//      and a page that loaded a second before the kill, which must
//   g  the browser stops again and again soon after its start: it asks before it opens the tabs, and loses none
// Synthetic pages and throwaway Profiles only. Commands are sent through the browser's loopback debugger, so nothing
// is typed or clicked on the screen. Headless; macOS only (the keys carry macOS key codes).
//   node tools/chromium-today-after-crash-qa.mjs [browser binary] [report] [cases, such as abc] [rounds] [--headed]
import assert from 'node:assert/strict';
import {readdir, readFile} from 'node:fs/promises';
import {join} from 'node:path';
import {origin, pause, Person, PROFILES, random, runCases, SPACES} from './chromium-crash-fixture.mjs';

// What the person does before the browser stops, and how it stops. Each round goes on from the one before it.
const ACTS = {
  async switching(person) { await person.switchFor(500 + random(3500)); },
  async oneWindow(person, round) {
    await person.go(random(4));
    await person.closeWindow(PROFILES[(round + 1) % PROFILES.length]);
    await pause(random(5000));
  },
  async allWindows(person) {
    for (const profile of [...PROFILES].sort(() => Math.random() - 0.5)) await person.closeWindow(profile);
    await pause(random(5000));
  },
  async lastTab(person, round) {
    const index = 2 + round % 3;
    if (person.pages[SPACES[index].name].length > 1) await person.closePages(index);
    await pause(1000 + random(3000));  // (what is closed is written within half a second)
  },
};
const stop = {kill: person => person.kill(), quit: person => person.quit()};
const again = (act, how, profile) => async (person, round) => { await act(person, round); await stop[how](person); await person.begun(profile); };
// What must not come back. Each round has Profiles of its own: what was closed stays closed.
async function closedStaysClosed(person) {
  const contexts = new Set((await person.targets()).map(t => t.browserContextId));
  await person.press('privateWindow');
  let blank;
  for (let i = 0; i < 50 && !blank; i++, await pause(100)) blank = (await person.targets()).find(t => !contexts.has(t.browserContextId));
  assert.ok(blank, 'no private window opened');
  await person.cdp.send('Page.navigate', {url: `${origin}private-1`}, await person.session(blank));
  await person.loaded('private-1');
  await person.press('closeTab', await person.show('b-2'));
  person.pages.b = person.pages.b.filter(p => p !== 'b-2');
  await person.press('clearToday', await person.show('c-2'));
  person.pages.c = ['c-pin'];
  await pause(1000 + random(500));  // (written within half a second)
  await person.kill();
  for (const profile of PROFILES) {
    const folder = join(person.directory, profile, 'Sessions');
    for (const file of await readdir(folder, {recursive: true, withFileTypes: true}))
      if (file.isFile()) assert.ok(!(await readFile(join(file.parentPath, file.name))).includes('private-1'), 'a private page is in ' + file.name);
  }
  await person.begun();
}

// A page that loaded a second before the kill comes back. (One that has not loaded is in no session, after a quit either.)
async function justOpened(person) {
  await person.go(4);
  const {browserContextId} = await person.show('d-3');
  await person.open(SPACES[4], 'd-4', browserContextId);
  await person.loaded('d-4');
  await pause(1000 + random(500));
  await person.kill();
  await person.begun();
}

// Three starts that each stop soon: the next one asks, and nothing is lost by waiting.
async function quickStops(person) {
  person.counting = true;
  await person.kill();
  for (let i = 0; i < 3; i++) { await person.start(); await pause(1500 + random(500)); await person.kill(); }
  await person.begun();
  await asks(person);
}
async function asks(person) {
  await pause(2000);
  assert.equal((await person.live()).filter(p => !p.endsWith('-pin')).join(), '', 'the start did not ask first');
  assert.equal((await person.saved(undefined, 500)).join(), '', 'the saved session changed while it asked');
}
const CASES = [
  ['a', 'every Space visited, then a kill', again(ACTS.switching, 'kill')],
  ['a', 'the same, and only one Profile opens at the next start', again(ACTS.switching, 'kill', 'Default')],
  ['b', 'one Profile\'s window closed, then a kill', again(ACTS.oneWindow, 'kill')],
  ['b', 'Cmd+W to the last tab of a Profile, then a kill', again(ACTS.lastTab, 'kill')],
  ['c', 'every window closed, then a kill', again(ACTS.allWindows, 'kill')],
  ['d', 'killed, killed while it starts, and killed soon after the next start', async person => {
    await person.kill();
    for (const ms of [random(2500), 500 + random(4500)]) { await person.start(false); await pause(ms); await person.kill(); }
    await person.begun();
  }],
  ['e', 'every Space visited, then a quit', again(ACTS.switching, 'quit')],
  ['e', 'the same, and only one Profile opens at the next start', again(ACTS.switching, 'quit', 'Default')],
  ['e', 'one Profile\'s window closed, then a quit', again(ACTS.oneWindow, 'quit')],
  ['e', 'Cmd+W to the last tab of a Profile, then a quit', again(ACTS.lastTab, 'quit')],
  ['e', 'every window closed, then a quit', again(ACTS.allWindows, 'quit')],
  ['f', 'closed, cleared and private pages stay away', closedStaysClosed, true],
  ['f', 'a page that loaded a second before the kill comes back', justOpened, true],
  ['g', 'after three quick stops it asks, again after one more; left alone for a minute, all is back', async person => {
    await quickStops(person);
    await person.kill();
    await person.begun();
    await asks(person);
    await pause(62000 - (Date.now() - person.since));
  }, true],
  ['g', 'after three quick stops it asks; passed over with a new window, the pages can be reopened, and come once', async person => {
    await quickStops(person);
    const page = await person.show('d-pin');
    await person.press('newWindow', page);
    await pause(2500);
    person.windows = 'several';  // (each window has the pins)
    let live;
    for (let i = 0; i < 6; i++) {
      await person.press('reopen', page);
      await pause(1200);
      live = await person.live();
      if (['d-1', 'd-2', 'd-3'].every(p => live.includes(p))) break;
    }
    assert.ok(['d-1', 'd-2', 'd-3'].every(p => live.includes(p)), 'not found again; open are ' + live);
    await pause(62000 - (Date.now() - person.since));
  }, true],
];

await runCases(CASES, 'TODAY_AFTER_CRASH');
