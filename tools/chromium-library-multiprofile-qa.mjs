// Synthetic loopback pages for native, three-Profile Library regression tests.
import {createServer} from 'node:http';
import {writeFile} from 'node:fs/promises';
const server=createServer((req,res)=>{
 const url=new URL(req.url,'http://127.0.0.1');
 const label=url.searchParams.get('profile')??'A';
 if(!/^[ABC]$/.test(label)) {res.writeHead(400).end();return;}
 if(url.pathname==='/file') {
  res.writeHead(200,{'content-type':'text/plain','content-disposition':`attachment; filename="Profile ${label} Notes.txt"`});
  res.end(`Synthetic download owned by Profile ${label}.\n`);return;
 }
 if(url.pathname==='/slow') {
  const size=64*1024*240;res.writeHead(200,{'content-type':'application/octet-stream','content-disposition':`attachment; filename="Profile ${label} Slow.bin"`,'content-length':size});
  let sent=0;const timer=setInterval(()=>{if(res.destroyed){clearInterval(timer);return;}res.write(Buffer.alloc(65536));sent+=65536;if(sent>=size){clearInterval(timer);res.end();}},500);
  res.on('close',()=>clearInterval(timer));return;
 }
 const page=url.pathname==='/archived'?'Recovery':'Workspace';
 res.writeHead(200,{'content-type':'text/html;charset=utf-8','cache-control':'no-store'});
 res.end(`<!doctype html><title>Profile ${label} ${page}</title><style>body{font:20px system-ui;margin:40px}a,button{display:block;margin:20px 0;padding:12px}output{display:block}</style><h1>Profile ${label} ${page}</h1><p>Synthetic content for isolated QA.</p><output id="marker"></output><button id="save">Save ${label} marker</button><a href="/file?profile=${label}">Download ${label} notes</a><a href="/slow?profile=${label}">Download ${label} slowly</a><a href="/archived?profile=${label}">Open ${label} recovery page</a><script>function show(){document.querySelector('output').textContent='Stored marker: '+(localStorage.getItem('library-marker')||'none')+'; Cookie: '+(document.cookie||'none')}document.querySelector('button').onclick=()=>{localStorage.setItem('library-marker','${label}');document.cookie='library_marker=${label}; SameSite=Lax';show()};show()</script>`);
});
await new Promise(r=>server.listen(0,'127.0.0.1',r));
const receipt={origin:`http://127.0.0.1:${server.address().port}`,profiles:{A:'Default',B:'Profile 1',C:'Profile 2'}};
await writeFile('build/library-multiprofile-fixture.json',JSON.stringify(receipt,null,2));
console.log(JSON.stringify(receipt));
for(const signal of ['SIGINT','SIGTERM']) process.on(signal,()=>server.close(()=>process.exit(0)));
