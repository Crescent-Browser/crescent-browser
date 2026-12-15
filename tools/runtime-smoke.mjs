import {createServer} from 'node:http';
import {spawn} from 'node:child_process';
import {resolve} from 'node:path';
import {mkdir, writeFile} from 'node:fs/promises';
const server=createServer((req,res)=>{res.writeHead(200,{'content-type':'text/html'});res.end('<!doctype html><title>Crescent test page</title><h1>Crescent local runtime probe</h1>');});
await new Promise(r=>server.listen(0,'127.0.0.1',r));
const dir=resolve('.data/runtime-smoke-'+Date.now());await mkdir(dir,{recursive:true});
const app=resolve('build/native/native/bootstrap/Debug/Crescent.app/Contents/MacOS/Crescent');
const child=spawn(app,[`--crescent-data-dir=${dir}`,`--url=http://127.0.0.1:${server.address().port}/`,`--load-extension=${resolve('tests/extension')}`,'--crescent-smoke-test','--crescent-runtime-probe','--disable-features=MacAppCodeSignClone,SystemNotifications'],{stdio:['ignore','pipe','pipe'],detached:true});
let output='';child.stdout.on('data',x=>output+=x);child.stderr.on('data',x=>output+=x);
const timer=setTimeout(()=>child.kill('SIGTERM'),25000);
const result=await new Promise(r=>{child.on('error',e=>r({error:e.message}));child.on('exit',(code,signal)=>r({code,signal}));});
clearTimeout(timer);try{process.kill(-child.pid,'SIGTERM');}catch{}server.close();await writeFile(resolve('build/runtime-smoke.log'),output);const pass=output.includes('EXTENSION_SMOKE_PASS')&&result.code===0;
console.log(JSON.stringify({pass,...result,dataDirectory:dir,log:'build/runtime-smoke.log'}));
if(!pass){console.log(output.slice(-3500));process.exitCode=1;}
