// Loopback-only page for native Markdown clipboard QA; no browser automation.
import {createServer} from 'node:http';
import {writeFile} from 'node:fs/promises';
const title='[Docs] *literal* & things 😄';
const html='<!doctype html><meta charset="utf-8"><title>[Docs] *literal* &amp; things 😄</title><style>body{font:20px system-ui;margin:60px;background:#eee9fc;color:#282339}textarea{width:90%;height:160px;font:18px monospace}</style><h1>Markdown clipboard QA</h1><p>Synthetic title with brackets, emphasis, an ampersand and emoji.</p><textarea aria-label="Markdown test field"></textarea>';
const server=createServer((request,response)=>{response.writeHead(200,{'content-type':'text/html; charset=utf-8','cache-control':'no-store'});response.end(request.url.startsWith('/untitled') ? html.replace('<title>[Docs] *literal* &amp; things 😄</title>','') : html);});
await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
const origin='http://127.0.0.1:'+server.address().port;
await writeFile('build/markdown-native-fixture.json',JSON.stringify({origin,title,query:'?utm_source=qa&id=a%2Fb&value=%26copy%3B#part'},null,2)+'\n');
console.log(origin);
for(const signal of ['SIGINT','SIGTERM'])process.on(signal,()=>server.close(()=>process.exit(0)));
