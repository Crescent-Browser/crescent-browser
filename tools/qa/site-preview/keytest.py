#!/usr/bin/env python3
"""keytest.py <app dir> <name> <port> [website] [foreground]: a page that calls preventDefault() on Cmd+D, Cmd+S, Cmd+Shift+C and Cmd+F (echo_server.py's /keys, as Google Sheets does).
With the focus in the page: Cmd+D must pin (and again unpin), Cmd+S must toggle the sidebar, Cmd+Shift+C must copy the clean URL, and the page must see none of those
three (Cmd+F, Use both by default, reaches the page first). With `website`: keybindings.toml gives Cmd+D to the website, and the page gets it and the tab does not pin.
Window screenshots only. Prints one PASS/FAIL line per check."""
import subprocess, sys, time, os, json, re, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, name, port = sys.argv[1:4]
website = 'website' in sys.argv[4:]
MODE = 'foreground' if 'foreground' in sys.argv[4:] else 'background'
TOOLS = os.path.dirname(os.path.abspath(__file__)); LOG = TOOLS + '/req.jsonl'
open(LOG, 'w').close()
cfg = os.path.expanduser('~/crescent-qa/favdot-config-%s' % name)
subprocess.run(['rm', '-rf', cfg]); os.makedirs(cfg)
if website:
    open(cfg + '/keybindings.toml', 'w').write('[all]\n"Mod+D" = { command = "tab.toggle_pin", priority = "website" }\n')
out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '1', 'https://github.com/org/repo', '--crescent-config-dir=' + cfg], capture_output=True, text=True).stdout.strip().split('\n')
pid = int(out[-1]); time.sleep(8)
wid = main_window(pid)['window_id']
results = []
def check(label, ok): results.append(ok); print(('PASS ' if ok else 'FAIL ') + label)
# the page, as the active tab
tab = json.loads(urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:%s/json/new?https://mail.google.com/keys' % port, method='PUT')).read())
time.sleep(4); urllib.request.urlopen('http://127.0.0.1:%s/json/activate/%s' % (port, tab['id'])); time.sleep(2)
def seen(): return [json.loads(l)['path'] for l in open(LOG) if json.loads(l)['path'].startswith('/keylog')]
def text(query):
    r = call('get_window_state', {'pid': pid, 'window_id': wid, 'query': query, 'max_elements': 30, 'timeout_ms': 3000})
    return r.get('tree_markdown', '')
def press(keys):
    call('run_steps', {'steps': [{'hotkey': {'keys': keys}}], 'pid': pid, 'window_id': wid, 'delivery_mode': MODE}); time.sleep(1.5)
def pinned(): return bool(re.search(r'keys page[^\n]*Pinned', text('keys page')))
def sidebar_shown(): return 'Hide Sidebar' in text('Sidebar')
call('clipboard_write', {'text': 'sentinel'})
check('before: the keys page is not pinned', not pinned())
check('before: sidebar shown', sidebar_shown())
shot(pid, wid, SHOTS + '/%s_0_before.png' % name)
press(['cmd', 'd']); pin1 = pinned(); shot(pid, wid, SHOTS + '/%s_1_cmd_d.png' % name)
press(['cmd', 'd']); pin2 = pinned()
if website:
    check('website first: Cmd+D did not pin', not pin1 and not pin2)
    check('website first: the page saw Cmd+D twice', seen().count('/keylog?d') == 2)
else:
    check('Cmd+D pins', pin1)
    check('Cmd+D again unpins', not pin2)
    check('the page did not see Cmd+D', '/keylog?d' not in seen())
press(['cmd', 's']); hidden = not sidebar_shown(); shot(pid, wid, SHOTS + '/%s_2_cmd_s.png' % name)
press(['cmd', 's']); back = sidebar_shown()
check('Cmd+S toggles the sidebar (hidden, then shown)', hidden and back)
check('the page did not see Cmd+S', '/keylog?s' not in seen())
press(['cmd', 'shift', 'c']); clip = call('clipboard_read', {'include_text': True}).get('text', '')
check('Cmd+Shift+C copied the clean URL (%r)' % clip, clip.startswith('https://mail.google.com/keys'))
check('the page did not see Cmd+Shift+C', '/keylog?shift%2Bc' not in seen())
press(['cmd', 'f'])
check('Cmd+F reached the page first (Use both)', '/keylog?f' in seen())
print('page saw:', seen())
shot(pid, wid, SHOTS + '/%s_3_end.png' % name)
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
subprocess.run(['rm', '-rf', cfg])
print('ALL PASS' if all(results) else 'SOME FAILED')
