#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// An existing data folder opened by a newer browser (another Chromium, say): four Profiles with five Spaces, their pins and Today pages, a cookie and a page's stored data, made by the old
// browser and left once by a quit and once by a kill. The new browser opens each twice: every page is there, in its Space, once, and the site still knows the person. Nothing else on the
// computer is read or changed.
//
//   CRESCENT_NEW_BROWSER=<newer browser binary> node tools/chromium-upgrade-qa.mjs <older browser binary> [report]
import assert from 'node:assert/strict';
import {writeFile} from 'node:fs/promises';
import {findTestBrowser} from './chromium-test-process.mjs';

const {pause, Person, reportPath} = await import('./chromium-crash-fixture.mjs');
if (!process.env.CRESCENT_NEW_BROWSER) { console.error('CRESCENT_NEW_BROWSER names the newer browser.'); process.exit(2); }
const newer = await findTestBrowser(process.env.CRESCENT_NEW_BROWSER);
const version = async person => (await person.cdp.send('Browser.getVersion')).product;
const results = [];
let filled;
try {
  filled = await Person.filled();
  for (const how of ['quit', 'kill']) {
    const person = await Person.from(filled), result = {how};
    results.push(result);
    try {
      result.old = await version(person);
      await person.visit();
      await person.loaded('a1-1');
      await person.evaluate(await person.show('a1-1'), "document.cookie = 'kept=yes; max-age=86400; path=/'; localStorage.setItem('kept', 'yes')");
      await pause(35000);  // (cookies are written within thirty seconds)
      await person[how]();
      person.binary = newer;
      for (const start of ['first', 'second']) {
        await person.begun();
        result.new = await version(person);
        const back = await person.returned();
        await person.loaded('a1-1');
        const site = await person.evaluate(await person.show('a1-1'), "document.cookie + ' ' + localStorage.getItem('kept')");
        result[start] = {pass: back.pass && site === 'kept=yes yes', site, ...back};
        await person.quit();
      }
      assert.notEqual(result.old, result.new, 'both browsers are the same version');
      result.pass = result.first.pass && result.second.pass;
    } catch (error) { result.pass = false; result.error = error.message; }
    console.log(JSON.stringify(result));
    await person.end();
  }
} finally {
  await filled?.end();
  await writeFile(reportPath, JSON.stringify(results, null, 2));
}
const pass = results.length === 2 && results.every(r => r.pass);
console.log(pass ? 'UPGRADE_PASS' : 'UPGRADE_FAIL');
process.exit(pass ? 0 : 1);
