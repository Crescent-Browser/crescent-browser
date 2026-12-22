#!/usr/bin/env python3
"""QA echo server for the Favorites dot / hover preview work.
Serves HTTPS on 127.0.0.1:PORT for any Host (the browser maps mail.google.com etc. to it with --host-resolver-rules).
Every request's identity headers go to LOG (jsonl). Never talks to the internet; holds no real account.
"""
import http.server, ssl, json, sys, time, zlib, struct, urllib.parse, os

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8443
LOG = sys.argv[2] if len(sys.argv) > 2 else '/tmp/favdot-requests.jsonl'
CERT, KEY = sys.argv[3], sys.argv[4]

GLYPH = {  # 5x7
 'M': ["10001","11011","10101","10101","10001","10001","10001"],
 'C': ["01110","10001","10000","10000","10000","10001","01110"],
 'G': ["01110","10001","10000","10111","10001","10001","01111"],
 'O': ["01110","10001","10001","10001","10001","10001","01110"],
 'N': ["10001","11001","10101","10101","10011","10001","10001"],
 'L': ["10000","10000","10000","10000","10000","10000","11111"],
 'F': ["11111","10000","10000","11110","10000","10000","10000"],
}
COLORS = {'mail.google.com': ((0xD9,0x30,0x25),'M'), 'calendar.google.com': ((0x1A,0x73,0xE8),'C'), 'github.com': ((0x24,0x29,0x2f),'G'),
          'outlook.office.com': ((0x00,0x78,0xD4),'O'), 'www.notion.so': ((0x30,0x30,0x30),'N'), 'linear.app': ((0x5E,0x6A,0xD2),'L'),
          'www.figma.com': ((0xF2,0x4E,0x1E),'F')}

def png(host):
    (r, g, b), letter = COLORS.get(host, ((0x80,0x80,0x80),'G'))
    W = H = 32
    rows = []
    gl = GLYPH.get(letter, GLYPH['G'])
    for y in range(H):
        row = bytearray([0])
        for x in range(W):
            px = (r, g, b, 255)
            gx, gy = (x - 6) // 4, (y - 3) // 3
            if 0 <= gx < 5 and 0 <= gy < 7 and (x - 6) >= 0 and (y - 3) >= 0 and gl[gy][gx] == '1':
                px = (255, 255, 255, 255)
            row += bytes(px)
        rows.append(bytes(row))
    raw = b''.join(rows)
    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')

PAGE = """<!doctype html><html><head><meta charset=utf-8><title>%(title)s</title>
<link rel=icon href="/favicon.png?h=%(host)s" type=image/png>
<style>
 body{margin:0;font:14px -apple-system,Helvetica,Arial;background:#fff;color:#202124}
 header{background:%(color)s;color:#fff;padding:10px 16px;font-size:18px}
 .wrap{display:flex}
 nav{width:200px;border-right:1px solid #ddd;padding:12px;display:none}
 main{flex:1;padding:12px}
 .row{padding:10px 8px;border-bottom:1px solid #eee}
 .row b{display:inline-block;width:140px}
 pre{background:#f6f8fa;padding:8px;white-space:pre-wrap;word-break:break-all;font-size:12px}
 @media (min-width: 600px){ nav{display:block} }
 .mode:before{content:"MOBILE LAYOUT (<600px)"}
 @media (min-width: 600px){ .mode:before{content:"DESKTOP LAYOUT (>=600px)"} }
 .mode{font-weight:700;font-size:16px;padding:6px 0}
</style></head><body>
<header>%(host)s &middot; %(path)s</header>
<div class=wrap><nav><div class=row>Inbox</div><div class=row>Starred</div><div class=row>Sent</div><div class=row>Drafts</div></nav>
<main><div class=mode></div>
<div class=row><b>Alice</b> Quarterly numbers - please review</div>
<div class=row><b>Bob</b> Lunch tomorrow?</div>
<div class=row><b>Carol</b> Re: design review notes</div>
<div class=row><b>Dan</b> Build is green again</div>
<pre id=info>...</pre></main></div>
<script>
 const d=navigator.userAgentData;
 const info={innerWidth:innerWidth,innerHeight:innerHeight,dpr:devicePixelRatio,ua:navigator.userAgent,uaData:d?{brands:d.brands,mobile:d.mobile,platform:d.platform}:null,cookie:document.cookie};
 document.getElementById('info').textContent=JSON.stringify(info,null,1);
 fetch('/probe?'+new URLSearchParams({w:innerWidth,h:innerHeight,ua:navigator.userAgent,mobile:d?d.mobile:'?'}));
</script></body></html>"""

KEYS = """<!doctype html><html><head><meta charset=utf-8><title>keys page</title></head><body>
<h1>Swallows Cmd+D, Cmd+S, Cmd+Shift+C and Cmd+F, as Sheets and Docs do</h1><pre id=log>(no key seen yet)</pre><input id=f autofocus>
<script>
 const seen=[]; document.getElementById('f').focus();
 addEventListener('keydown', e => {
   if (!e.metaKey) return;
   const name=(e.shiftKey?'shift+':'')+e.key.toLowerCase();
   if (['d','s','f','c'].includes(e.key.toLowerCase())) {
     e.preventDefault(); seen.push(name);
     document.getElementById('log').textContent='page saw: '+seen.join(', ');
     fetch('/keylog?'+encodeURIComponent(name));
   }
 }, true);
</script></body></html>"""

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def do_GET(self):
        host = (self.headers.get('Host') or '').split(':')[0]
        u = urllib.parse.urlparse(self.path)
        keep = ['User-Agent','Sec-CH-UA','Sec-CH-UA-Mobile','Sec-CH-UA-Platform','Sec-CH-UA-Platform-Version','Sec-CH-UA-Full-Version-List','Sec-CH-UA-Arch','Sec-CH-UA-Bitness','Sec-CH-UA-Model','Sec-CH-UA-Full-Version','Accept-Language','Sec-Fetch-Dest','Sec-Fetch-Mode','Sec-Fetch-Site','Sec-Fetch-User','Cookie','Referer']
        rec = {'t': round(time.time(), 3), 'host': host, 'path': self.path, 'headers': {k: self.headers.get(k) for k in keep if self.headers.get(k) is not None}}
        with open(LOG, 'a') as f: f.write(json.dumps(rec) + '\n')
        if u.path == '/favicon.png':
            body = png(urllib.parse.parse_qs(u.query).get('h', [host])[0]); ctype = 'image/png'
        elif u.path == '/keys':
            body = KEYS.encode(); ctype = 'text/html; charset=utf-8'
        elif u.path in ('/probe', '/__mark', '/keylog'):
            body = b'ok'; ctype = 'text/plain'
        else:
            color = '#%02x%02x%02x' % COLORS.get(host, ((0x80,0x80,0x80),'G'))[0]
            unread = host in ('mail.google.com', 'outlook.office.com') and 'plain' not in u.query
            title = ('(2) Inbox - %s' % host) if unread else 'Echo %s' % host
            body = (PAGE % {'title': title, 'host': host, 'path': u.path, 'color': color}).encode(); ctype = 'text/html; charset=utf-8'
        self.send_response(200)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Set-Cookie', 'sid=TESTCOOKIE; Path=/; Secure; SameSite=Lax')
        self.send_header('Accept-CH', 'Sec-CH-UA-Full-Version-List, Sec-CH-UA-Platform-Version, Sec-CH-UA-Arch, Sec-CH-UA-Bitness, Sec-CH-UA-Model')
        self.end_headers()
        self.wfile.write(body)

srv = http.server.ThreadingHTTPServer(('127.0.0.1', PORT), H)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.minimum_version = ssl.TLSVersion.TLSv1_2; ctx.load_cert_chain(CERT, KEY)
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
print('echo server on', PORT, flush=True)
srv.serve_forever()
