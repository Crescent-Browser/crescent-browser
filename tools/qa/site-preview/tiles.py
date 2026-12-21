#!/usr/bin/env python3
"""tiles.py <app dir> <port> [dim]: Favorites grids of 1, 2 and 4 tiles, every tile's page wanting attention (echo pages with an unread title); screenshots of the grid.
With "dim": the Dim unloaded tabs setting is on, and the Favorites are unloaded after loading (their dot should dim with them)."""
import subprocess, sys, time, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, port = sys.argv[1:3]
dim = len(sys.argv) > 3 and sys.argv[3] == 'dim'
TOOLS = os.path.dirname(os.path.abspath(__file__))
urls = 'https://mail.google.com/mail/u/1/#inbox,https://outlook.office.com/mail/1/inbox,https://mail.google.com/mail/u/2/#inbox,https://outlook.office.com/mail/2/inbox'
prefs = '{"crescent":{"appearance":{"dim_unloaded":true}}}' if dim else ''
for n in (1, 2, 4):
    env = dict(os.environ, PREFS=prefs)
    name = 'tiles%d%s' % (n, 'dim' if dim else '')
    out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, str(n), urls], capture_output=True, text=True, env=env).stdout.strip().split('\n')
    pid = int(out[-1]); time.sleep(8)
    wid = main_window(pid)['window_id']
    for i in range(n):
        click_name(pid, wid, 'p%04ds0 Bench pin - Pinned' % i); time.sleep(3)
    # move the selection off the Favorites, to a Today tab
    click_name(pid, wid, 't0000s0 Bench today'); time.sleep(2)
    move(900, 700); time.sleep(1)
    shot(pid, wid, SHOTS + '/%s.png' % name)
    print(name, 'shot')
    subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
