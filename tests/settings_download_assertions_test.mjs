import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtemp, mkdir, writeFile, rm} from 'node:fs/promises';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {snapshotDownloads, assertDownloadDelta, downloadContents} from '../tools/settings-download-assertions.mjs';

test('Old files cannot satisfy a later download; collisions and cancellation are checked separately', async t => {
  const dir = await mkdtemp(join(tmpdir(), 'crescent-download-assertions-'));
  t.after(() => rm(dir, {recursive:true, force:true}));
  await writeFile(join(dir, 'Quarterly Report.txt'), downloadContents);
  const before = await snapshotDownloads(dir);
  await assert.rejects(assertDownloadDelta(before, dir), /found 0/);
  assert.deepEqual(await assertDownloadDelta(before, dir, 0), []);
  await writeFile(join(dir, 'Quarterly Report (1).txt'), downloadContents);
  assert.deepEqual(await assertDownloadDelta(before, dir), ['Quarterly Report (1).txt']);
  await assert.rejects(assertDownloadDelta(before, dir, 0), /found 1/);
  await assert.rejects(assertDownloadDelta(await snapshotDownloads(dir), dir), /found 0/);
  await writeFile(join(dir, 'Quarterly Report.txt'), 'overwritten');
  await assert.rejects(assertDownloadDelta(before, dir), /existing file changed/);
});

test('Wrong destination, partial files and incorrect response bytes fail', async t => {
  const dir = await mkdtemp(join(tmpdir(), 'crescent-download-assertions-'));
  t.after(() => rm(dir, {recursive:true, force:true}));
  const before = await snapshotDownloads(dir);
  await assert.rejects(assertDownloadDelta(before, dir + '-other'), /another folder/);
  const pending = join(dir, 'Quarterly Report.txt.crdownload');
  await writeFile(pending, downloadContents);
  await assert.rejects(assertDownloadDelta(before, dir), /regular expression/);
  await rm(pending);
  await writeFile(join(dir, 'Quarterly Report.txt'), 'wrong response');
  await assert.rejects(assertDownloadDelta(before, dir), /Expected values to be strictly equal/);
});

test('CLI requires a fresh checkpoint and consumes it once', async t => {
  const cwd = await mkdtemp(join(tmpdir(), 'crescent-download-cli-'));
  t.after(() => rm(cwd, {recursive:true, force:true}));
  const dir = join(cwd, 'files');
  await mkdir(dir);
  await mkdir(join(cwd, 'build'));
  await writeFile(join(cwd, 'build/crescent-settings-controls-fixture.json'), JSON.stringify({chosen:dir}));
  const script = fileURLToPath(new URL('../tools/chromium-settings-qa.mjs', import.meta.url));
  const run = action => spawnSync(process.execPath, [script, action, 'chosen'], {cwd, encoding:'utf8'});
  assert.notEqual(run('assert').status, 0);
  assert.equal(run('checkpoint').status, 0);
  assert.notEqual(run('checkpoint').status, 0);
  assert.notEqual(run('assert').status, 0);
  assert.equal(run('assert-none').status, 0);
  assert.equal(run('checkpoint').status, 0);
  await writeFile(join(dir, 'Quarterly Report.txt'), downloadContents);
  assert.equal(run('assert').status, 0);
  assert.notEqual(run('assert').status, 0);
});
