// Who writes crescent.synced_accounts: mac_sync_smoke runs the judgement (synced_accounts.h: FillSyncedAccounts), the writers are browser code and are read here.
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {join} from 'node:path';
import test from 'node:test';
import {fileURLToPath} from 'node:url';

const root = join(fileURLToPath(new URL('.', import.meta.url)), '..', 'chromium', 'crescent');
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const sync = read('mac_sync.cc');
const body = head => {
  const from = sync.indexOf(head);
  assert.ok(from >= 0, head);
  return sync.slice(from, sync.indexOf('\n}', from));
};

test('a name is written down in one place, which asks what the looks hold', () => {
  const writes = readdirSync(root, {recursive: true}).filter(file => /\.(cc|mm|h)$/.test(file)).flatMap(file =>
    [...read(file).matchAll(/(SetDict|ScopedDictPrefUpdate \w+\([^;]*)[^;]*kSyncedAccountsPref/g)].map(() => file));
  assert.deepEqual(writes, ['mac_sync.cc', 'mac_sync.cc']);
  assert.match(body('bool MacSync::WriteSyncedAccounts('), /FillSyncedAccounts\(&all, found, unsettled_accounts_, linked\)/);
  assert.match(body('void ForgetSynced('), /if \(all\.Remove\(folder\)\) local->SetDict\(kSyncedAccountsPref/);  // the other one only takes away
});

test('the hold of a look is there before the look\'s own names are written, and goes with a claim', () => {
  const look = body('void MacSync::OnSyncedAccountsRead(');
  assert.ok(look.indexOf('unsettled_accounts_ = std::move(scan.unsettled);') < look.indexOf('WriteSyncedAccounts('));
  assert.match(read('cloud_account.cc'), /primary\.BaseName\(\)\.AsUTF8Unsafe\(\), sync->UnsettledAccounts\(\)\)/);
});
