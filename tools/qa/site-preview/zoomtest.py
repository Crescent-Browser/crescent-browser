#!/usr/bin/env python3
"""zoomtest.py <app dir> <name> <port>: the real tab's saved zoom for the echo host is 150%; the hover preview's FIRST layout (the page's first /probe) must still be ~717 CSS px."""
import subprocess, sys, time, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
import cdp
appdir, name, port = sys.argv[1:4]
TOOLS = os.path.dirname(os.path.abspath(__file__)); LOG = TOOLS + '/req.jsonl'
def mark(m): subprocess.run(['curl', '-sk', '--resolve', 'mail.google.com:8443:127.0.0.1', 'https://mail.google.com:8443/__mark?' + m], capture_output=True)
open(LOG, 'w').close()
urls = 'https://mail.google.com/mail/u/1/#inbox,https://calendar.google.com/calendar/u/2/r,https://github.com/org/repo,https://www.notion.so/page'
out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '4', urls], capture_output=True, text=True).stdout.strip().split('\n')
pid = int(out[-1]); time.sleep(8)
wid = main_window(pid)['window_id']
click_name(pid, wid, 'p0000s0 Bench pin - Pinned'); time.sleep(4)
for _ in range(3):   # Cmd-= three times: 110, 125, 150 per cent, saved for mail.google.com
    call('run_steps', {'steps': [{'hotkey': {'keys': ['cmd', '=']}}], 'pid': pid, 'window_id': wid}); time.sleep(0.7)
time.sleep(1)
print('real tab after zoom:', cdp.evaluate(port, 'u/1/#inbox', 'JSON.stringify({w:innerWidth,dpr:devicePixelRatio})'))
mark('preview-hover'); move(300, 600); time.sleep(0.5); move(77, 123); time.sleep(0.3); move(79, 125); time.sleep(5)
print('other windows:', windows_shot(pid, wid, SHOTS + '/%s_preview.png' % name))
print('preview:', cdp.evaluate(port, 'u/1/', 'JSON.stringify({w:innerWidth,dpr:devicePixelRatio,title:document.title,url:location.href})') )
print('real tab after preview:', cdp.evaluate(port, 'u/1/#inbox', 'JSON.stringify({w:innerWidth,dpr:devicePixelRatio})'))
move(900, 700); time.sleep(1)
shot(pid, wid, SHOTS + '/%s_window.png' % name)
# the first layout of each page load: the page's first /probe
probes = [json.loads(l) for l in open(LOG)]
for r in probes:
    if r['path'].startswith('/__mark'): print('--', r['path'])
    elif r['path'].startswith('/probe'): print('probe', r['path'].split('&ua=')[0])
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
