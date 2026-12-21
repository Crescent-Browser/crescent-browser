#!/usr/bin/env python3
"""Small helper around the cua-driver CLI (on the mini). Usage as a module: from cua import *"""
import json, subprocess, sys, time, os
CD = os.path.expanduser('~/.local/bin/cua-driver')
SHOTS = os.environ.get('QA_SHOTS', os.path.expanduser('~/crescent-qa/favdot-shots'))
os.makedirs(SHOTS, exist_ok=True)
def call(tool, args):
    r = subprocess.run([CD, 'call', tool, json.dumps(args)], capture_output=True, text=True)
    try: return json.loads(r.stdout)
    except Exception: return {'raw': r.stdout[:500], 'err': r.stderr[:300]}
def windows(pid):
    return call('list_windows', {'pid': pid}).get('windows', [])
def main_window(pid):
    ws = [w for w in windows(pid) if w['bounds']['width'] > 600]
    return ws[0]
def shot(pid, wid, out):
    call('get_window_state', {'pid': pid, 'window_id': wid, 'include_accessibility_tree': False, 'screenshot_out_file': out})
def click_name(pid, wid, name, role=None):
    step = {'click': dict({'name': name}, **({'role': role} if role else {}))}
    r = call('run_steps', {'steps': [step], 'pid': pid, 'window_id': wid})
    return {k: r.get(k) for k in ('executed', 'failed_step', 'steps', 'error')}
def click_xy(pid, wid, x, y, mode='background'):
    return call('run_steps', {'steps': [{'click': {'x': x, 'y': y}}], 'pid': pid, 'window_id': wid, 'delivery_mode': mode}).get('executed')
def move(x, y):
    return call('move_cursor', {'x': x, 'y': y, 'scope': 'desktop', 'delivery_mode': 'foreground'})
def tree(pid, wid, query=None, max_elements=120):
    a = {'pid': pid, 'window_id': wid, 'max_elements': max_elements, 'timeout_ms': 3000}
    if query: a['query'] = query
    return call('get_window_state', a)

def windows_shot(pid, main_wid, out):
    """The app's own windows only (never the whole desktop, which shows the person's files): the main window's capture with the capture of each other window of the app
    (a hover preview, a hover card) pasted where it is. Returns the sizes of the other windows."""
    from PIL import Image
    main = [w for w in windows(pid) if w['window_id'] == main_wid][0]
    base = out + '.main.png'
    shot(pid, main_wid, base)
    img = Image.open(base).convert('RGB')
    others = [w for w in windows(pid) if w['window_id'] != main_wid and w['bounds']['width'] > 60 and w['bounds']['height'] > 40]
    for w in others:
        part = out + '.w%d.png' % w['window_id']
        shot(pid, w['window_id'], part)
        try:
            img.paste(Image.open(part).convert('RGB').resize((int(w['bounds']['width']), int(w['bounds']['height']))),
                      (int(w['bounds']['x'] - main['bounds']['x']), int(w['bounds']['y'] - main['bounds']['y'])))
        finally:
            os.remove(part)
    img.save(out); os.remove(base)
    return [(w['bounds']['width'], w['bounds']['height']) for w in others]
