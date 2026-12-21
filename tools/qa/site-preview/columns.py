#!/usr/bin/env python3
"""columns.py <app dir> <name> <port>: a Profile whose stored Favorites per row is 6 (an old choice) and six Favorites. The grid must wrap 4 + 2, and Settings must show 4.
Window screenshots only: the grid, and Settings > Appearance with its Favorites per row control."""
import subprocess, sys, time, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, name, port = sys.argv[1:4]
TOOLS = os.path.dirname(os.path.abspath(__file__))
urls = ','.join('https://news.example/%d' % i for i in range(6))
env = dict(os.environ, PREFS='{"crescent":{"appearance":{"favorite_columns":6}}}')
out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '6', urls], capture_output=True, text=True, env=env).stdout.strip().split('\n')
pid = int(out[-1]); time.sleep(8)
wid = main_window(pid)['window_id']
shot(pid, wid, SHOTS + '/%s_grid.png' % name)
main_wid = wid
app_menu = [item for item in call('invoke_menu', {'pid': pid, 'path': ['x']}).get('refusal', {}).get('message', '').split('"') if item.startswith('Crescent QA')][0]
call('invoke_menu', {'pid': pid, 'path': [app_menu, 'Settings…']}); time.sleep(3)
wid = [w for w in windows(pid) if w['window_id'] != main_wid][0]['window_id']
r = call('get_window_state', {'pid': pid, 'window_id': wid, 'query': 'Appearance', 'max_elements': 30, 'timeout_ms': 3000})
print([l.strip() for l in r.get('tree_markdown', '').split('\n') if 'ppearance' in l][:5])
click_name(pid, wid, 'Appearance'); time.sleep(2)
r = call('get_window_state', {'pid': pid, 'window_id': wid, 'query': 'Favorites per row', 'max_elements': 30, 'timeout_ms': 3000})
print([l.strip() for l in r.get('tree_markdown', '').split('\n') if 'avorites' in l or 'AXPopUp' in l][:6])
print('control value:', [l.strip() for l in r.get('tree_markdown', '').split('\n') if 'PopUp' in l])
call('set_window_frame', {'pid': pid, 'window_id': wid, 'x': 200, 'y': 20, 'width': 780, 'height': 1000}); time.sleep(2)  # tall enough for the whole page
shot(pid, wid, SHOTS + '/%s_settings.png' % name)
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
