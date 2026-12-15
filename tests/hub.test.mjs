import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtempSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {Journal} from '../packages/hub/journal.mjs';
function envelope(commandId='op1') {return {version:1,commandId,keyEpoch:1,payloadVersion:1,nonce:Buffer.alloc(24,1).toString('base64'),ciphertext:Buffer.alloc(64,2).toString('base64'),signature:Buffer.alloc(64,3).toString('base64')};}
test('durable receipts, retries, collision rejection, ordered replay and tenant isolation',()=>{
 const dir=mkdtempSync(join(tmpdir(),'crescent-journal-'));let j;
 try{
  const file=join(dir,'journal.sqlite');j=new Journal(file);j.enroll('vaultA','device1');j.enroll('vaultB','device2');
  assert.deepEqual(j.append('vaultA','device1',envelope()),{seq:1,duplicate:false});
  for(let i=0;i<100;i++)assert.deepEqual(j.append('vaultA','device1',envelope()),{seq:1,duplicate:true});
  assert.throws(()=>j.append('vaultA','device1',{...envelope(),ciphertext:Buffer.alloc(64,4).toString('base64')}),/different payload/);
  assert.equal(j.append('vaultA','device1',envelope('op2')).seq,2);
  assert.throws(()=>j.replay('vaultA','device2'),/not authorized/);
  assert.equal(j.append('vaultB','device2',envelope()).seq,1);
  assert.deepEqual(j.replay('vaultA','device1',1).map(r=>r.seq),[2]);
  j.close();j=new Journal(file);assert.deepEqual(j.append('vaultA','device1',envelope()),{seq:1,duplicate:true});
  j.revoke('vaultA','device1');assert.throws(()=>j.append('vaultA','device1',envelope('op3')),/not authorized/);assert.throws(()=>j.replay('vaultA','device1'),/not authorized/);
 }finally{j?.close();rmSync(dir,{recursive:true,force:true});}
});
test('envelope boundary rejects plaintext fields, unsafe IDs, unsupported versions and excessive payloads',()=>{
 const j=new Journal(':memory:');try{
  j.enroll('v','d');
  for(const change of [{url:'https://example.com'},{commandId:'../escape'},{version:2},{ciphertext:'not base64!'},{ciphertext:Buffer.alloc(260000).toString('base64')}])assert.throws(()=>j.append('v','d',{...envelope(),...change}));
  assert.deepEqual(j.replay('v','d'),[]);
 }finally{j.close();}
});

test('committed envelopes survive abrupt process exit without a close call', async()=>{
 const {spawnSync}=await import('node:child_process');
 const dir=mkdtempSync(join(tmpdir(),'crescent-crash-'));let j;
 try{
  const file=join(dir,'journal.sqlite');
  const moduleURL=new URL('../packages/hub/journal.mjs',import.meta.url).href;
  const script=`import {Journal} from ${JSON.stringify(moduleURL)};const j=new Journal(${JSON.stringify(file)});j.enroll('v','d');j.append('v','d',${JSON.stringify(envelope())});process.exit(19);`;
  const child=spawnSync(process.execPath,['--input-type=module','-e',script],{encoding:'utf8'});
  assert.equal(child.status,19,child.stderr);
  j=new Journal(file);assert.equal(j.replay('v','d').length,1);assert.equal(j.append('v','d',envelope()).duplicate,true);
 }finally{j?.close();rmSync(dir,{recursive:true,force:true});}
});
