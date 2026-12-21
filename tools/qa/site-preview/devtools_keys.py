#!/usr/bin/env python3
"""devtools_keys.py <app dir> <name> <port>: docked DevTools open on the swallowing page, the focus in its pane. Its Sources panel takes Cmd+S (Save); a listener injected into the
front-end does the same (preventDefault, and logs the key), so Cmd+S there must reach DevTools and must not toggle the sidebar. As the control, Cmd+S with the focus in the page toggles it.
Without the guard the browser takes the key first (macOS asks the window's key equivalents before the front-end) and DevTools never sees it."""
import subprocess, sys, time, os, json, re, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
appdir, name, port = sys.argv[1:4]
TOOLS = os.path.dirname(os.path.abspath(__file__))
pid = int(subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '1', 'https://github.com/org/repo'], capture_output=True, text=True).stdout.strip().split('\n')[-1]); time.sleep(8)
wid = main_window(pid)['window_id']
tab = json.loads(urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:%s/json/new?https://mail.google.com/keys' % port, method='PUT')).read())
time.sleep(4); urllib.request.urlopen('http://127.0.0.1:%s/json/activate/%s' % (port, tab['id'])); time.sleep(2)
def text(q): return call('get_window_state', {'pid': pid, 'window_id': wid, 'query': q, 'max_elements': 30, 'timeout_ms': 3000}).get('tree_markdown', '')
def shown(): return 'Hide Sidebar' in text('Sidebar')
def press(keys): call('run_steps', {'steps': [{'hotkey': {'keys': keys}}], 'pid': pid, 'window_id': wid}); time.sleep(1.5)
press(['cmd', 'alt', 'i']); time.sleep(3)
click_xy(pid, wid, 947, 57, 'foreground'); time.sleep(2)      # the Sources tab of DevTools, docked on the right
click_xy(pid, wid, 980, 400, 'foreground'); time.sleep(1)     # a place in its panel
import cdp
cdp.evaluate(port, 'devtools://', "window.__keys=[]; addEventListener('keydown', e => { if (e.metaKey && e.key.toLowerCase()==='s') { e.preventDefault(); window.__keys.push('cmd+s'); } }, true); 1")
shot(pid, wid, SHOTS + '/%s_sources.png' % name)
before = shown(); press(['cmd', 's']); in_devtools = shown()
print('focus in DevTools: DevTools saw %s; sidebar before=%s after Cmd+S=%s -> %s' % (cdp.evaluate(port, 'devtools://', 'JSON.stringify(window.__keys)'), before, in_devtools, 'PASS (kept)' if in_devtools == before else 'toggled'))
if in_devtools != before: press(['cmd', 's'])
click_xy(pid, wid, 324, 236, 'foreground'); time.sleep(1)     # the page's input field
before = shown(); press(['cmd', 's']); in_page = shown()
print('DevTools has seen', cdp.evaluate(port, 'devtools://', 'JSON.stringify(window.__keys)'), 'in all; focus in the page: sidebar before=%s after Cmd+S=%s -> %s' % (before, in_page, 'PASS (toggled)' if in_page != before else 'not toggled'))
shot(pid, wid, SHOTS + '/%s_after.png' % name)
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
