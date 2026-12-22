#!/usr/bin/env python3
"""scenario.py <app dir> <name> <tab-first|preview-first> <port> [hover-hold-seconds]
Fresh profile, echo server's log cleared, one Favorite (mail.google.com/mail/u/1/) among four. Records the headers of the Favorite's tab load and of its hover preview."""
import subprocess, sys, time, os, json, signal
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, name, order, port = sys.argv[1:5]
TOOLS = os.path.dirname(os.path.abspath(__file__))
LOG = TOOLS + '/req.jsonl'  # the echo server's log (start it with this path, see README.md)
def mark(m):
    subprocess.run(['curl', '-sk', '--resolve', 'mail.google.com:8443:127.0.0.1', 'https://mail.google.com:8443/__mark?' + m], capture_output=True)
open(LOG, 'w').close()
urls = 'https://mail.google.com/mail/u/1/#inbox,https://calendar.google.com/calendar/u/2/r,https://github.com/org/repo,https://www.notion.so/page'
out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '4', urls], capture_output=True, text=True).stdout.strip().split('\n')
pid = int(out[-1]); print('pid', pid)
time.sleep(8)
w = main_window(pid); wid = w['window_id']
def tab():
    mark('tab-load'); print(click_name(pid, wid, 'p0000s0 Bench pin - Pinned')['steps'][0].get('ok')); time.sleep(4)
def preview():
    mark('preview-hover'); move(300, 600); time.sleep(0.5); move(77, 123); time.sleep(0.3); move(79, 125); time.sleep(4)
    print('other windows:', windows_shot(pid, wid, SHOTS + '/%s_preview.png' % name))
    move(900, 700); time.sleep(1)
if order == 'tab-first': tab(); preview()
else: preview(); tab()
mark('end')
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
