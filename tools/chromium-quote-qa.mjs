// Task-owned native Shared Quotes fixture. UI and clipboard proof use Cua.
import {createServer} from 'node:http';
import {mkdtemp,mkdir,writeFile,readFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import assert from 'node:assert/strict';
const receipt='build/crescent-quote-qa-fixture.json';
if(process.argv[2]==='assert'){
  assert.ok(['on','off'].includes(process.argv[3]));
  const fixture=JSON.parse(await readFile(receipt,'utf8'));
  assert.ok(fixture.directory.startsWith(resolve(tmpdir(),'crescent-quote-qa-')));
  assert.equal(fixture.profile,resolve(fixture.directory,'profile'));
  assert.equal(await readFile(resolve(fixture.directory,'.crescent-quote-fixture'),'utf8'),'Crescent synthetic quote QA\n');
  const prefs=JSON.parse(await readFile(resolve(fixture.profile,'Default/Preferences'),'utf8'));
  assert.equal(prefs.profile.name,'QA Quotes');
  assert.equal(prefs.crescent?.shared_quotes??true,process.argv[3]==='on');
  console.log('SHARED_QUOTES_SAVED_PREFERENCE_PASS');
}else{
  assert.ok(!process.argv[2]||process.argv[2]==='serve');
  const directory=await mkdtemp(resolve(tmpdir(),'crescent-quote-qa-'));
  const profile=resolve(directory,'profile');await mkdir(resolve(profile,'Default'),{recursive:true});
  await writeFile(resolve(directory,'.crescent-quote-fixture'),'Crescent synthetic quote QA\n');
  await writeFile(resolve(profile,'Default/Preferences'),JSON.stringify({profile:{name:'QA Quotes',using_default_name:false},crescent:{auto_archive_hours:0}}));
  await writeFile(resolve(profile,'Local State'),JSON.stringify({browser:{confirm_to_quit:false},profile:{info_cache:{Default:{name:'QA Quotes',is_using_default_name:false}}}}));
  const html=await readFile('tools/settings-quote-fixture.html');
  const server=createServer((request,response)=>{
    if(request.url==='/favicon.ico'){response.writeHead(204).end();return;}
    response.writeHead(200,{'content-type':'text/html;charset=utf-8','cache-control':'no-store'});
    response.end(request.url==='/other-document'?'<title>Other QA document</title><h1>Other document</h1><p>No quote selection here.</p>':html);
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const origin=`http://127.0.0.1:${server.address().port}`;
  const fixture={directory,profile,origin,launchArguments:[`--user-data-dir=${profile}`,'--profile-directory=Default','--no-first-run','--no-default-browser-check','--use-mock-keychain','--disable-background-networking','--disable-component-update',origin]};
  await writeFile(receipt,JSON.stringify(fixture,null,2)+'\n');console.log(JSON.stringify(fixture,null,2));
  for(const signal of ['SIGINT','SIGTERM'])process.on(signal,()=>{server.closeAllConnections();server.close(()=>process.exit(0));});
}
