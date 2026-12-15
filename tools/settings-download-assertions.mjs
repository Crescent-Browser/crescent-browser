// Assertions operate on task-owned fixture folders, independently of prefs/UI.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFile, readdir} from 'node:fs/promises';
import {resolve} from 'node:path';

export const downloadContents = 'Crescent settings download fixture\n';

export async function snapshotDownloads(folder) {
  const entries = {};
  for (const name of (await readdir(folder)).sort()) {
    const data = await readFile(resolve(folder, name));
    entries[name] = createHash('sha256').update(data).digest('hex');
  }
  return {folder: resolve(folder), entries};
}

export async function assertDownloadDelta(before, folder, expected = 1) {
  assert.equal(resolve(folder), before.folder, 'Checkpoint belongs to another folder');
  const after = await snapshotDownloads(folder);
  for (const [name, hash] of Object.entries(before.entries)) {
    assert.equal(after.entries[name], hash, 'An existing file changed or disappeared: ' + name);
  }
  const added = Object.keys(after.entries).filter(name => !(name in before.entries));
  assert.equal(added.length, expected, `Expected ${expected} new completed download(s), found ${added.length}`);
  for (const name of added) {
    assert.match(name, /^Quarterly Report(?: \(\d+\))?\.txt$/);
    assert.equal(await readFile(resolve(folder, name), 'utf8'), downloadContents);
  }
  return added;
}
