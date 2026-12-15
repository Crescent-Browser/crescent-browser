// Copyright 2026 Crescent Authors. MIT License.
// Do the merged rules decide requests like the one-rule-per-filter rules? Requests are made up from a seeded sample of the
// one-rule-per-filter set, and chrome.declarativeNetRequest.testMatchOutcome answers for both builds of the rules.
//
//   node check_merge.mjs <naive extension folder> <merged extension folder> [samples]
import {readFileSync} from 'node:fs';
import {createProfile, startServer, resolverRules, launch, loadUnpacked, extensionPage, removeProfile, save, log, sleep} from './harness.mjs';

const [naiveDir, mergedDir, wanted = '3000'] = process.argv.slice(2);
const SETS = ['ads', 'trackers', 'cookiebanners'];
const rulesOf = dir => Object.fromEntries(SETS.map(s => [s, new Map(JSON.parse(readFileSync(`${dir}/rules/${s}.json`)).map(r => [r.id, r]))]));
const naive = rulesOf(naiveDir), merged = rulesOf(mergedDir);

let seed = 7;
const random = () => { seed = (seed * 48271) % 2147483647; return seed / 2147483647; };
const requests = [];
const all = SETS.flatMap(s => [...naive[s].values()]).filter(r => r.condition.urlFilter);
while (requests.length < Number(wanted)) {
  const r = all[Math.floor(random() * all.length)];
  const c = r.condition;
  let f = c.urlFilter.replace(/^\|\|/, 'http://').replace(/^\|/, '').replace(/\|$/, '').replace(/\*/g, 'x').replace(/\^/g, '/');
  if (!/^[a-z]+:\/\//.test(f)) f = `http://site-${Math.floor(random() * 50)}.example/${f.replace(/^\/+/, '')}`;
  try { new URL(f); } catch { continue; }
  const types = c.resourceTypes || ['script', 'image', 'xmlhttprequest', 'sub_frame'].filter(t => !(c.excludedResourceTypes || []).includes(t));
  const type = types[Math.floor(random() * types.length)];
  const initiator = random() < 0.15 ? new URL(f).origin : `http://${c.initiatorDomains?.[0] ?? 'news.example'}`;
  requests.push({url: f, type, initiator});
}

const server = await startServer();
const outcome = async dir => {
  const p = await createProfile('merge-check');
  const b = await launch(p, {resolver: resolverRules({port: server.port, testHosts: ['*.test']})});
  const {id} = await loadUnpacked(b, dir);
  const page = await extensionPage(b, id);
  await sleep(2000);
  const out = [];
  for (let i = 0; i < requests.length; i += 250) {
    out.push(...await page.eval(`(async () => { const out = []; for (const q of ${JSON.stringify(requests.slice(i, i + 250))}) {
      try { const r = await chrome.declarativeNetRequest.testMatchOutcome(q); out.push(r.matchedRules.map(m => [m.rulesetId, m.ruleId])); }
      catch (e) { out.push('error ' + e.message); } } return out; })()`));
  }
  await b.stop(); await removeProfile(p);
  return out;
};
const a = await outcome(naiveDir), m = await outcome(mergedDir);
await server.close();
// Per ruleset the browser reports the rule that decides: compare the set of (ruleset, action) pairs.
const verdict = (answer, rules) => typeof answer === 'string' ? answer : answer.map(([s, id]) => `${s}:${rules[s].get(id).action.type}`).sort().join(' ') || 'none';
const differences = [];
const tally = {};
requests.forEach((q, i) => {
  const x = verdict(a[i], naive), y = verdict(m[i], merged);
  const kind = x === 'none' ? 'none' : x.includes(':block') ? 'block' : 'other';
  tally[kind] = (tally[kind] || 0) + 1;
  if (x !== y) differences.push({...q, naive: x, merged: y});
});
const result = {samples: requests.length, naiveOutcomes: tally, differences: differences.length, examples: differences.slice(0, 15)};
await save('check-merge.json', result);
await log(`check_merge: ${result.differences} differences in ${result.samples}`);
console.log(JSON.stringify(result, null, 1));
