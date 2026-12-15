// Exercise the real extensions WebUI with task-owned MV3 commands and Profiles.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {mkdtemp,mkdir,readFile,writeFile,unlink} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {findTestBrowser,ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
const app=await findTestBrowser(process.argv[2]);
const report=process.argv[3]??'build/extension-shortcuts-result.json';
const root=await mkdtemp(resolve(tmpdir(),'crescent-extension-shortcuts-'));
const data=resolve(root,'profile'),extension=resolve(root,'extension');
await mkdir(extension);await mkdir(data);
await writeFile(resolve(root,'.crescent-extension-shortcuts-fixture'),'Synthetic Crescent extension shortcuts QA\n');
await writeFile(resolve(extension,'manifest.json'),JSON.stringify({manifest_version:3,name:'Crescent command QA',version:'0.0.1',background:{service_worker:'worker.js'},commands:{'qa-command':{suggested_key:{default:'Ctrl+Shift+Y',mac:'Command+Shift+Y'},description:'Run Crescent QA command'}}}));
await writeFile(resolve(extension,'worker.js'),'chrome.commands.onCommand.addListener(()=>{});\n');
for(const [directory,name] of [['Default','QA Empty Extensions'],['Profile 1','QA Extension Commands']]){
 await mkdir(resolve(data,directory));await writeFile(resolve(data,directory,'Preferences'),JSON.stringify({profile:{name,using_default_name:false},crescent:{auto_archive_hours:0}}));
}
const fixture={root,data,extension,app};await writeFile('build/extension-shortcuts-fixture.json',JSON.stringify(fixture,null,2)+'\n');
const checks=[];const pause=ms=>new Promise(r=>setTimeout(r,ms));
async function connect(url){const socket=new WebSocket(url);await new Promise((r,j)=>{const timer=setTimeout(()=>j(Error('CDP connection timeout')),5000);socket.onopen=()=>{clearTimeout(timer);r()};socket.onerror=e=>{clearTimeout(timer);j(e)}});let id=0;const pending=new Map();socket.onmessage=e=>{const m=JSON.parse(e.data);if(!m.id)return;const p=pending.get(m.id);if(!p)return;pending.delete(m.id);clearTimeout(p.timer);m.error?p.reject(Error(JSON.stringify(m.error))):p.resolve(m.result);};return {socket,send(method,params={}){return new Promise((resolve,reject)=>{const key=++id;const timer=setTimeout(()=>{pending.delete(key);reject(Error(method+' timed out'))},15000);pending.set(key,{resolve,reject,timer});socket.send(JSON.stringify({id:key,method,params}));})},close(){socket.close();for(const p of pending.values()){clearTimeout(p.timer);p.reject(Error('CDP closed'))}pending.clear()}};}
async function round(profile,load,test){
 await unlink(resolve(data,'DevToolsActivePort')).catch(e=>{if(e.code!=='ENOENT')throw e});
 const child=spawn(app,['--headless=new',`--user-data-dir=${data}`,`--profile-directory=${profile}`,...(load?[`--load-extension=${extension}`]:[]),'--remote-debugging-port=0','--remote-debugging-address=127.0.0.1','--use-mock-keychain','--no-first-run','--no-default-browser-check','--disable-background-networking',ONLY_LOCAL_HOSTS,'about:blank'],{detached:true,stdio:['ignore','pipe','pipe']});
 let finished=false,output='';const exit=new Promise(r=>{child.once('exit',(code,signal)=>{finished=true;r({code,signal})});child.once('error',e=>{finished=true;r({error:String(e)})})});
 for(const s of [child.stdout,child.stderr])s.on('data',d=>output=(output+d).slice(-6000));let browser,page;
 try{
  let port,path;
  for(let n=0;n<250&&!finished;n++){try{[port,path]=(await readFile(resolve(data,'DevToolsActivePort'),'utf8')).trim().split('\n');if(/^\d+$/.test(port)&&/^\/devtools\/browser\/[\w-]+$/.test(path))break;}catch{}await pause(100)}
  assert.ok(port&&!finished,'Browser startup failed: '+output);
  browser=await connect(`ws://127.0.0.1:${port}${path}`);
  const {targetId}=await browser.send('Target.createTarget',{url:'chrome://extensions/shortcuts'});
  let target;for(let n=0;n<100;n++){target=(await (await fetch(`http://127.0.0.1:${port}/json/list`,{signal:AbortSignal.timeout(3000)})).json()).find(t=>t.id===targetId);if(target?.webSocketDebuggerUrl)break;await pause(100)}
  assert.ok(target,'Extensions target did not open');page=await connect(target.webSocketDebuggerUrl);
  await page.send('Emulation.setDeviceMetricsOverride',{width:500,height:700,deviceScaleFactor:1,mobile:false});
  const evaluate=async expression=>{const r=await page.send('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert.ok(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result?.value};
  let ready=false;for(let n=0;n<100;n++){ready=await evaluate('!!document.querySelector("extensions-manager")?.shadowRoot');if(ready)break;await pause(100)}assert.ok(ready);
  await evaluate('document.querySelector("extensions-manager").whenPageInitializedForTest().then(()=>true)');
  let panel=false;for(let n=0;n<100;n++){panel=await evaluate('!!document.querySelector("extensions-manager")?.shadowRoot?.querySelector("extensions-keyboard-shortcuts")?.shadowRoot?.querySelector("#container")');if(panel)break;await pause(100)}assert.ok(panel,'Keyboard shortcuts panel did not render');
  await test(evaluate);
 }finally{
  page?.close();if(browser){await Promise.race([browser.send('Browser.close').catch(()=>{}),exit,pause(1500)]);browser.close()}
  if(!finished)await Promise.race([exit,pause(3000)]);
  if(!finished){try{process.kill(-child.pid,'SIGTERM')}catch{}await Promise.race([exit,pause(2000)])}
  if(!finished){try{process.kill(-child.pid,'SIGKILL')}catch{}await exit}
  child.stdout.destroy();child.stderr.destroy();
 }
}
const state=`(()=>{const m=document.querySelector('extensions-manager');const k=m.shadowRoot.querySelector('extensions-keyboard-shortcuts');return {page:m.currentPage_?.page,heading:k?.shadowRoot?.querySelector('h2')?.textContent.trim(),empty:k?.shadowRoot?.querySelector('#empty-shortcuts')?.textContent.trim(),cards:k?.shadowRoot?.querySelectorAll('.shortcut-card').length,scopeLabels:[...k?.shadowRoot?.querySelectorAll('select option')??[]].map(o=>o.textContent.trim()),scopeRights:[...k?.shadowRoot?.querySelectorAll('select')??[]].map(e=>e.getBoundingClientRect().right),cardRights:[...k?.shadowRoot?.querySelectorAll('.shortcut-card')??[]].map(e=>e.getBoundingClientRect().right),viewport:innerWidth,items:k?.items.map(i=>({id:i.id,name:i.name,commands:i.commands.map(c=>({name:c.name,keybinding:c.keybinding}))}))}})()`;
try{
 await round('Default',false,async evaluate=>{const r=await evaluate(state);assert.equal(r.page,'keyboard-shortcuts');assert.equal(r.heading,'Keyboard shortcuts');assert.equal(r.cards,0);assert.equal(r.empty,'No extensions with keyboard shortcuts in this Profile.');checks.push('EMPTY_SHORTCUT_PAGE_VISIBLE_PASS')});
 await round('Profile 1',true,async evaluate=>{
  const r=await evaluate(state);assert.equal(r.cards,1);assert.ok(r.scopeLabels.includes('In Crescent'));assert.ok(r.cardRights.every(x=>x<=r.viewport+1));assert.ok(r.scopeRights.every(x=>x<=r.viewport+1));assert.equal(r.empty,undefined);const item=r.items.find(i=>i.name==='Crescent command QA');assert.ok(item);assert.ok(item.commands.find(c=>c.name==='qa-command').keybinding);
  const key=process.platform==='darwin'?'Command+Shift+U':'Ctrl+Shift+U';
  const result=await evaluate(`new Promise(resolve=>chrome.developerPrivate.updateExtensionCommand({extensionId:${JSON.stringify(item.id)},commandName:'qa-command',keybinding:${JSON.stringify(key)}},()=>resolve({error:chrome.runtime.lastError?.message??null})))`);assert.equal(result.error,null);
  let changed;for(let n=0;n<60;n++){changed=await evaluate(state);if(changed.items.find(i=>i.id===item.id)?.commands.some(c=>c.name==='qa-command'&&c.keybinding.includes('U')))break;await pause(100)}assert.ok(changed.items.find(i=>i.id===item.id).commands.some(c=>c.name==='qa-command'&&c.keybinding.includes('U')));checks.push('REAL_MV3_COMMAND_DISPLAY_AND_UPDATE_PASS');checks.push('NARROW_EXTENSION_EDITOR_LAYOUT_AND_CRESCENT_SCOPE_PASS');
 });
 await round('Profile 1',true,async evaluate=>{const r=await evaluate(state);assert.ok(r.items.find(i=>i.name==='Crescent command QA')?.commands.some(c=>c.name==='qa-command'&&c.keybinding.includes('U')));checks.push('EXTENSION_BINDING_FULL_RESTART_WITH_FIXTURE_RELOAD_PASS')});
 await round('Default',true,async evaluate=>{const r=await evaluate(state);assert.ok(r.items.find(i=>i.name==='Crescent command QA')?.commands.some(c=>c.name==='qa-command'&&c.keybinding.includes('Y')&&!c.keybinding.includes('U')));checks.push('EXTENSION_COMMAND_PROFILE_ISOLATION_PASS')});
 await writeFile(report,JSON.stringify({pass:true,date:new Date().toISOString(),checks,fixture,scope:'Synthetic headless macOS Profiles and mock keychain. The CLI-loaded fixture is reloaded for restart checks; store/unpacked-install persistence is not certified. Native Settings menu routing is tested separately with Cua.'},null,2)+'\n');console.log(checks.join('\n'));
}catch(error){await writeFile(report,JSON.stringify({pass:false,date:new Date().toISOString(),checks,error:String(error),fixture},null,2)+'\n');throw error}
