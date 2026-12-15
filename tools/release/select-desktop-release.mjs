#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
//
// Which GitHub release the website's desktop download button offers. The website
// reads this repository's release list; every product has its own tag family
// (desktop-v*, ios-v*, android-v*, later hub-v*), so the button may only look at
// desktop releases. A phone release published later must not replace the desktop
// download, which is why the list is filtered and never read as "the newest
// release" (GitHub's releases/latest endpoint does exactly that).
//
// Two tag families are desktop releases: desktop-vMAJOR.MINOR.PATCH, which every
// new release is made under, and browser-vMAJOR.MINOR.PATCH, the first release's
// old name (browser-v0.1.0). Releases are never renamed, so the button reads both
// and offers the highest version across them (desktop-v0.1.1 beats browser-v0.1.0);
// at the same version the new name wins. tools/release/tags.py is the Python side.
//
// Usage: gh api --paginate --slurp repos/Crescent-Browser/crescent-browser/releases \
//          | node tools/release/select-desktop-release.mjs
// Reads the release list (a JSON array, or an array of pages) on stdin and prints the
// chosen release as JSON; exits 1 when no stable desktop release exists. No dependencies.

import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

// The tag a new release is made under: the shape the release workflow and tools/release/verify.py accept.
// Each part is 0 or up to five digits without a leading zero (tools/release/tags.py and make_dmg.py hold the same rule).
export const DESKTOP_TAG = /^desktop-v(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})$/;
// The first release's old name, still a published desktop release (history; no new release is made under it).
export const LEGACY_DESKTOP_TAG = /^browser-v(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})$/;

/** The version of a desktop release tag (either family) as [major, minor, patch], or null for any other tag. */
export function desktopVersion(tag) {
  if (typeof tag !== 'string') return null;
  const match = DESKTOP_TAG.exec(tag) ?? LEGACY_DESKTOP_TAG.exec(tag);
  return match ? match.slice(1).map(Number) : null;
}

const newer = (a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2];
const isCurrentName = tag => DESKTOP_TAG.test(tag);

/**
 * The stable desktop release with the highest version across both tag families
 * (`desktop-vX.Y.Z` and the old `browser-vX.Y.Z`), not a draft, not a pre-release.
 * At the same version the desktop-v tag wins. Releases of other products and their
 * publication order are ignored. Returns null when there is none.
 */
export function selectDesktopRelease(releases) {
  let best = null;
  for (const release of releases.flat()) {
    if (!release || release.draft === true || release.prerelease === true) continue;
    const version = desktopVersion(release.tag_name);
    if (!version) continue;
    const order = best ? newer(version, best.version) : 1;
    if (order > 0 || (order === 0 && isCurrentName(release.tag_name) && !isCurrentName(best.release.tag_name))) best = {release, version};
  }
  return best ? best.release : null;
}

async function main() {
  const chunks = [];
  for await (const chunk of process.stdin) chunks.push(chunk);
  let releases;
  try {
    releases = JSON.parse(Buffer.concat(chunks).toString('utf8'));
    if (!Array.isArray(releases)) throw new Error('expected a JSON array');
  } catch (error) {
    console.error(`select-desktop-release: cannot read the release list: ${error.message}`);
    return 2;
  }
  const release = selectDesktopRelease(releases);
  if (!release) {
    console.error('select-desktop-release: no stable desktop release (desktop-v* or browser-v*) in the list');
    return 1;
  }
  console.log(JSON.stringify(release));
  return 0;
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) process.exitCode = await main();
