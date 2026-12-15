import {createServer} from 'node:http';
import {writeFile} from 'node:fs/promises';
const html=`<!doctype html><meta charset="utf-8"><title>Protected Today QA</title><style>body{font:20px system-ui;margin:60px;background:#eee9fc;color:#282339}button{font:inherit;padding:20px;margin:10px}</style><h1>Protected Today QA</h1><button onclick="window.onbeforeunload=e=>{e.preventDefault();e.returnValue='';};this.textContent='Protection enabled';">Protect this page</button><button onclick="window.onbeforeunload=null;document.querySelector('p').textContent='Protection cleared';">Allow close</button><p>Synthetic beforeunload cancellation fixture.</p>`;
const server=createServer((req,res)=>{res.writeHead(200,{'content-type':'text/html; charset=utf-8','cache-control':'no-store'});res.end(html);});
await new Promise(r=>server.listen(0,'127.0.0.1',r));
const origin='http://127.0.0.1:'+server.address().port;
await writeFile('build/today-protected-fixture.json',JSON.stringify({origin})+'\n');
console.log(origin);
for(const s of ['SIGINT','SIGTERM'])process.on(s,()=>server.close(()=>process.exit(0)));
