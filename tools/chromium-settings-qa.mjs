// Synthetic settings fixture. Cua owns all UI input; this server supplies
// downloads and checks the resulting files independently of stored prefs.
import {createServer} from 'node:http';
import {mkdtemp, mkdir, writeFile, readFile, unlink, copyFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve, basename} from 'node:path';
import assert from 'node:assert/strict';
import {snapshotDownloads, assertDownloadDelta, downloadContents as contents} from './settings-download-assertions.mjs';

const receipt = 'build/crescent-settings-controls-fixture.json';
const checkpointFile = 'build/crescent-settings-controls-download-checkpoint.json';
const action = process.argv[2];
if (['checkpoint', 'assert', 'assert-none'].includes(action)) {
  const fixture = JSON.parse(await readFile(receipt, 'utf8'));
  const folder = fixture[process.argv[3]];
  assert.ok([fixture.first, fixture.second, fixture.chosen].includes(folder));
  if (action === 'checkpoint') {
    // A checkpoint is consumed exactly once. Never replace an unverified step.
    await writeFile(checkpointFile, JSON.stringify(await snapshotDownloads(folder)), {flag:'wx'});
    console.log(JSON.stringify({checkpoint:true, folder:basename(folder)}));
  } else {
    const before = JSON.parse(await readFile(checkpointFile, 'utf8'));
    const files = await assertDownloadDelta(before, folder, action === 'assert-none' ? 0 : 1);
    await unlink(checkpointFile);
    console.log(JSON.stringify({pass:true,folder:basename(folder),newFiles:files,check:'Fresh download delta and exact bytes; checkpoint consumed'},null,2));
  }
} else {
  assert.ok(!action || action === 'serve', 'Usage: serve | checkpoint <folder> | assert <folder> | assert-none <folder>');
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-settings-controls-'));
  const profile = resolve(directory, 'profile');
  const first = resolve(directory, 'first'), second = resolve(directory, 'second'), chosen = resolve(directory, 'chosen folder');
  for (const folder of [first, second, chosen, resolve(profile,'Default'), resolve(profile,'Profile 1')]) await mkdir(folder,{recursive:true});
  const ids = ['7b8a70f7-f788-4ab1-a683-eb16b9f14e13','62cbcd36-2305-4b81-bfac-493c60ce7f3b'];
  const extended = process.argv.includes('--parity');
  const preferences = (name,path,spaceCount) => ({
    ...(extended ? {translate_site_blocklist_with_time:{'fixture.test':'13200000000000000'},translate_site_blacklist:['fixture.test'],translate_blocked_languages:['en','fr']} : {}),
    profile:{name,using_default_name:false}, download:{default_directory:path,prompt_for_download:false},
    savefile:{default_directory:path}, crescent:{auto_archive_hours:0,workspace_registry:{version:1,spaces:ids.slice(0,spaceCount).map((id,i)=>({id,name:i?'Work':'Home'}))}}
  });
  await writeFile(resolve(profile,'Default/Preferences'),JSON.stringify(preferences('QA Personal',first,2)));
  await writeFile(resolve(profile,'Profile 1/Preferences'),JSON.stringify(preferences('QA Work',second,1)));
  await writeFile(resolve(profile,'Local State'),JSON.stringify({browser:{confirm_to_quit:false},profile:{info_cache:{Default:{name:'QA Personal',is_using_default_name:false},'Profile 1':{name:'QA Work',is_using_default_name:false}}}}));
  const server=createServer((request,response)=>{
    if(request.url?.startsWith('/download')){
      response.writeHead(200,{'content-type':'text/plain','content-disposition':'attachment; filename="Quarterly Report.txt"','cache-control':'no-store'});response.end(contents);return;
    }
    if(request.url==='/favicon.ico'){response.writeHead(204).end();return;}
    response.writeHead(200,{'content-type':'text/html;charset=utf-8','cache-control':'no-store'});
    response.end('<!doctype html><title>Crescent settings QA</title><style>body{font:22px system-ui;margin:50px;background:#eee9fc;color:#292339}a{display:block;padding:20px;margin:20px 0;background:white;border-radius:10px}</style><h1>Crescent settings QA</h1><p>Synthetic files only. Change download settings, then use these links.</p><a href="/download?first">Download report</a><a href="/download?second">Download another report</a>');
  });
  await new Promise(r=>server.listen(0,'127.0.0.1',r));
  const fixture={directory,profile,first,second,chosen,origin:'http://127.0.0.1:'+server.address().port,
    launchArguments:[`--user-data-dir=${profile}`,'--profile-directory=Default','--no-first-run','--no-default-browser-check','--use-mock-keychain','--disable-background-networking','about:blank']};
  if (extended) {
    await copyFile('tools/settings-pip-fixture.html',resolve(directory,'pip.html'));
    await copyFile('.cache/chromium/src/media/test/data/bear.webm',resolve(directory,'bear.webm'));
    fixture.pipFixture = resolve(directory,'pip.html');
    fixture.mediaProvenance = 'Pinned Chromium media/test/data/bear.webm; used locally for QA only';
  }
  await writeFile(receipt,JSON.stringify(fixture,null,2)+'\n');console.log(JSON.stringify(fixture,null,2));
  for(const signal of ['SIGINT','SIGTERM'])process.on(signal,()=>{server.closeAllConnections();server.close(()=>process.exit(0));});
}
