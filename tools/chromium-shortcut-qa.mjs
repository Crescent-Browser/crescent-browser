// Task-owned browser/website shortcut fixture; native input belongs to Cua.
import {createServer} from 'node:http';
import {mkdtemp,mkdir,writeFile,readFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import assert from 'node:assert/strict';
const receipt='build/crescent-shortcut-qa-fixture.json';
const commandMatch=(await readFile('chromium/crescent/sidebar_commands.h','utf8')).match(/kToggleSidebarCommand = (\d+)/);
assert.ok(commandMatch,'Toggle Sidebar command must exist');
const command=Number(commandMatch[1]);
const primary=process.platform==='darwin'?16:4; // Pinned ui/events/event_constants.h.
const flags=await readFile('.cache/chromium/src/ui/events/event_constants.h','utf8');
assert.match(flags,/EF_COMMAND_DOWN = 1 << 4/);assert.match(flags,/EF_CONTROL_DOWN = 1 << 2/);assert.match(flags,/EF_SHIFT_DOWN = 1 << 1/);
if(process.argv[2]==='assert'){
  assert.ok(['browser','website','both','default'].includes(process.argv[3]),'Expected browser, website, both or default');
  const fixture=JSON.parse(await readFile(receipt,'utf8'));
  assert.ok(fixture.directory.startsWith(resolve(tmpdir(),'crescent-shortcut-qa-')));
  assert.equal(fixture.profile,resolve(fixture.directory,'profile'));
  assert.equal(await readFile(resolve(fixture.directory,'.crescent-shortcut-fixture'),'utf8'),'Crescent synthetic shortcut QA\n');
  const state=JSON.parse(await readFile(resolve(fixture.profile,'Local State'),'utf8'));
  assert.equal(state.profile.info_cache.Default.name,'QA Shortcuts');
  const overrides=state.crescent?.shortcut_overrides;
  if(process.argv[3]==='default'){
    assert.ok(!overrides||Object.keys(overrides).length===0||Object.keys(overrides.bindings??{}).length===0);
  }else{
    // The product saves version 2, with the priority by name (crescent/settings_shortcuts.h).
    assert.equal(overrides.version,2);
    assert.deepEqual(overrides.bindings[String(command)],{key:89,modifiers:primary|2,priority:process.argv[3]});
  }
  console.log('SHORTCUT_SAVED_CONFIGURATION_PASS');
}else{
  assert.ok(!process.argv[2]||process.argv[2]==='serve');
  const directory=await mkdtemp(resolve(tmpdir(),'crescent-shortcut-qa-'));
  const profile=resolve(directory,'profile');await mkdir(resolve(profile,'Default'),{recursive:true});
  await mkdir(resolve(profile,'Profile 1'),{recursive:true});
  await writeFile(resolve(directory,'.crescent-shortcut-fixture'),'Crescent synthetic shortcut QA\n');
  await writeFile(resolve(profile,'Default/Preferences'),JSON.stringify({profile:{name:'QA Shortcuts',using_default_name:false},crescent:{auto_archive_hours:0}}));
  await writeFile(resolve(profile,'Profile 1/Preferences'),JSON.stringify({profile:{name:'QA Shortcuts Peer',using_default_name:false},crescent:{auto_archive_hours:0}}));
  // Seed one valid, task-only remap to exercise the backend before the editor.
  await writeFile(resolve(profile,'Local State'),JSON.stringify({browser:{confirm_to_quit:false},profile:{info_cache:{Default:{name:'QA Shortcuts',is_using_default_name:false},'Profile 1':{name:'QA Shortcuts Peer',is_using_default_name:false}}},crescent:{shortcut_overrides:{version:2,bindings:{[command]:{key:89,modifiers:primary|2,priority:'browser'}}}}}));
  const html=await readFile('tools/settings-shortcut-fixture.html');
  const server=createServer((request,response)=>{
    if(request.url==='/favicon.ico'){response.writeHead(204).end();return;}
    response.writeHead(200,{'content-type':'text/html;charset=utf-8','cache-control':'no-store'});response.end(html);
  });
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  const origin=`http://127.0.0.1:${server.address().port}`;
  const fixture={directory,profile,origin,launchArguments:[`--user-data-dir=${profile}`,'--profile-directory=Default','--no-first-run','--no-default-browser-check','--use-mock-keychain','--disable-background-networking','--disable-component-update',origin]};
  await writeFile(receipt,JSON.stringify(fixture,null,2)+'\n');console.log(JSON.stringify(fixture,null,2));
  for(const signal of ['SIGINT','SIGTERM'])process.on(signal,()=>{server.closeAllConnections();server.close(()=>process.exit(0));});
}
