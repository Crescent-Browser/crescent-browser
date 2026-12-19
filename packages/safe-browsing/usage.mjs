#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Billed Web Risk calls per UTC day and what they cost at list price:
//   SAFE_BROWSING_USAGE_KEY="$(cat <key file>)" node usage.mjs [dev|production]
const ORIGINS = {
  dev: 'https://safebrowsing-dev.crescentbrowser.com',
  production: 'https://safebrowsing.crescentbrowser.com',
};
const DOLLARS_PER_CALL = 50 / 1000;

const name = process.argv[2] ?? 'dev';
const key = process.env.SAFE_BROWSING_USAGE_KEY?.trim();
if (!Object.hasOwn(ORIGINS, name) || !key) {
  console.error('usage: SAFE_BROWSING_USAGE_KEY=<key> node usage.mjs [dev|production]');
  process.exit(2);
}
const response = await fetch(`${ORIGINS[name]}/usage`, { headers: { authorization: `Bearer ${key}` } });
if (!response.ok) {
  console.error(`${name}: HTTP ${response.status} (404 means a wrong key, or none set on the Worker)`);
  process.exit(1);
}
const { budget, days } = await response.json();
const line = (label, calls) => console.log(`${label.padEnd(12)}${String(calls).padStart(6)} calls  $${(calls * DOLLARS_PER_CALL).toFixed(2)}`);
console.log(`${name}: billed lookups by UTC day (budget ${budget} a day)`);
for (const [day, calls] of Object.entries(days)) line(day, calls);
line('total', Object.values(days).reduce((sum, calls) => sum + calls, 0));
