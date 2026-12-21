#!/usr/bin/env python3
"""horizontal_keys.py <app dir> <name> <port>: tabs on top (no sidebar): Cmd+S has nothing to toggle there, so browser first must not swallow it: the page gets it. Cmd+D still pins."""
import subprocess, sys, time, os, json, re, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, name, port = sys.argv[1:4]
TOOLS = os.path.dirname(os.path.abspath(__file__)); LOG = TOOLS + '/req.jsonl'
open(LOG, 'w').close()
env = dict(os.environ, PREFS='{"vertical_tabs":{"enabled":false}}')
pid = int(subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '1', 'https://github.com/org/repo'], capture_output=True, text=True, env=env).stdout.strip().split('\n')[-1]); time.sleep(8)
wid = main_window(pid)['window_id']
tab = json.loads(urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:%s/json/new?https://mail.google.com/keys' % port, method='PUT')).read())
time.sleep(4); urllib.request.urlopen('http://127.0.0.1:%s/json/activate/%s' % (port, tab['id'])); time.sleep(2)
def seen(): return [json.loads(l)['path'] for l in open(LOG) if json.loads(l)['path'].startswith('/keylog')]
def press(keys): call('run_steps', {'steps': [{'hotkey': {'keys': keys}}], 'pid': pid, 'window_id': wid}); time.sleep(1.5)
press(['cmd', 's'])
# (the screenshot shows the tabs on top)
print('the page saw Cmd+S:', '/keylog?s' in seen(), '-> PASS' if '/keylog?s' in seen() else '-> FAIL (swallowed)')
shot(pid, wid, SHOTS + '/%s_horizontal.png' % name)
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
