#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""A Space's card on the Library's Spaces page against the real sidebar of the same Space, so that the two cannot drift apart.

Starts a throwaway browser with one invented Space (Favorites, pins, an open and a shut folder, open tabs), takes the sidebar's picture and
frames and then the card's, and compares: every tile, title, row and button has the same size and the same place from the grid's corner; and,
pixel by pixel, what is drawn on the backdrop is the same (the backdrop is a gradient as tall as its own column, so each picture is read
against its own). Prints what differs and fails when something does.

macOS, with cua-driver (it reads windows; nothing is clicked with the pointer) and Pillow:
  /usr/bin/python3 tools/spaces-page-parity.py /path/CrescentQA.app [--look '{"theme":"afterglow","scheme":"light"}'] [--favorites 0..12] [--behind] [--out folder]
"""
import argparse, hashlib, http.server, json, os, re, shutil, signal, subprocess, sys, tempfile, threading, time, uuid
from PIL import Image, ImageChops

arg = argparse.ArgumentParser()
arg.add_argument('app'); arg.add_argument('--look'); arg.add_argument('--favorites', type=int, default=6); arg.add_argument('--out')
arg.add_argument('--behind', action='store_true')
arg.add_argument('--driver', default=os.path.expanduser('~/.local/bin/cua-driver'))
o = arg.parse_args()
work = tempfile.mkdtemp(prefix='crescent-parity-'); out = o.out or work; os.makedirs(out, exist_ok=True)
uid = lambda s: str(uuid.UUID(hashlib.sha256(s.encode()).hexdigest()[:32], version=4))

class Site(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        name = (self.headers.get('Host') or 'x').split('.')[0].capitalize(); body = ('<!doctype html><title>%s</title>' % name).encode()
        if self.path != '/': self.send_response(404); self.end_headers(); return
        self.send_response(200); self.send_header('content-type', 'text/html'); self.send_header('content-length', str(len(body))); self.end_headers(); self.wfile.write(body)
web = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site); threading.Thread(target=web.serve_forever, daemon=True).start()

FAVORITES = ['mail', 'calendar', 'maps', 'notes', 'music', 'photos', 'weather', 'files', 'board', 'reader', 'video', 'clock'][:o.favorites]
SPACE, OPEN, SHUT = uid('space'), uid('open'), uid('shut')
pin = lambda site, **more: {'id': uid(site), 'url': 'http://%s.test/' % site, 'space': SPACE, 'title': site.capitalize(), **more}
folder = lambda id, name, shut, before, slot: {'id': id, 'name': name, 'space_id': SPACE, 'parent_id': '', 'collapsed': shut, 'before_pin': uid(before) if before else '', 'slot': slot}
crescent = {'onboarding': {'completed': True}, 'auto_archive_hours': 0, 'profile_emoji': '🏠',
            'workspace_registry': {'version': 1, 'spaces': [{'id': SPACE, 'name': 'Home', 'icon': '🏠', **({'look': json.loads(o.look)} if o.look else {})}]},
            'sidebar_folders': {'version': 1, 'folders': [folder(OPEN, 'Recipes', False, 'library', 2), folder(SHUT, 'Trips', True, '', 3)]},
            'kept_pins': [pin(s, favorite=True) for s in FAVORITES] + [pin(s) for s in ('news', 'garden')] + [pin(s, folder=OPEN) for s in ('bread', 'soups')] + [pin('library'), pin('trains', folder=SHUT)]}
os.makedirs(work + '/data/Default'); json.dump({'crescent': crescent}, open(work + '/data/Default/Preferences', 'w'))
subprocess.run(['/usr/bin/open', '-g', '-n', o.app, '--args', '--user-data-dir=' + work + '/data', '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--test-type',
                '--disable-features=MacAppCodeSignClone,SystemNotifications', '--host-resolver-rules=MAP *.test 127.0.0.1:%d, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost' % web.server_port, *['http://%s.test/' % s for s in ('shop', 'forum', 'museum')]], check=True)

def call(tool, **a):
    r = subprocess.run([o.driver, 'call', tool, json.dumps(a)], capture_output=True, text=True)
    try: return json.loads(r.stdout)
    except ValueError: return {}
def until(f, why, seconds=20):
    end = time.time() + seconds
    while time.time() < end:
        v = f()
        if v: return v
        time.sleep(.3)
    raise SystemExit('timed out: ' + why)
def browser():
    for p in subprocess.run(['pgrep', '-f', 'user-data-dir=' + work + '/data'], capture_output=True, text=True).stdout.split():
        c = subprocess.run(['ps', '-o', 'command=', '-p', p], capture_output=True, text=True).stdout
        if 'Helper' not in c and 'crashpad' not in c and 'pgrep' not in c: return int(p)
pid = until(browser, 'the browser started')
def elements():
    r = call('get_window_state', pid=pid, window_id=wid, full_output=True, include_screenshot=False, max_elements=900, timeout_ms=6000)
    return [(e.get('role'), e.get('label') or e.get('title') or '', e.get('frame') or {}) for e in r.get('elements') or []]
def picture(name):
    # In front, or with --behind as it opened: a window behind others draws some of the sidebar's text in the system's grey for such windows. (Another app may take the front at any time: the red
    # button at the window's corner says how it is in the picture.)
    path = '%s/%s.png' % (out, name)
    for _ in range(12):
        if not o.behind: call('bring_to_front', pid=pid, window_id=wid)
        time.sleep(.6)
        call('get_window_state', pid=pid, window_id=wid, include_accessibility_tree=False, screenshot_out_file=path); im = Image.open(path).convert('RGB')
        k = im.size[0] / next(w['bounds']['width'] for w in call('list_windows', pid=pid)['windows'] if w['window_id'] == wid)
        front = any(r > 200 and g < 130 for r, g, _ in im.crop([round(v * k) for v in (10, 14, 34, 38)]).getdata())
        if front != o.behind: return im
    raise SystemExit('the window was not %s for the picture' % ('behind' if o.behind else 'in front'))
def press(name): return call('run_steps', pid=pid, window_id=wid, steps=[{'click': {'role': 'button', 'name': name}}])
box = lambda f: (f['x'], f['y'], f['w'], f['h'])

# What each element is called in the sidebar and on the card, by one name for both.
def named(all, card):
    got = {}
    for role, name, f in all:
        if not f: continue
        if card:
            m = re.match(r'(?:Open Favorite|Open pin|Open tab|Collapse folder|Expand folder): (.*)$', name)
            key = m[1] if m else {'New Tab': 'New Tab', 'Show Space: Home': 'title'}.get(name)
        else:
            m = re.match(r'(?:Open pin|Collapse folder|Expand folder): (.*)$', name) or (role == 'AXRadioButton' and re.match(r'(\w+)', name))
            key = m[1] if m else {'New Tab': 'New Tab'}.get(name)
        if key: got.setdefault(key, box(f))
    return got

failed = []
def check(what, ok, more=''):
    print(('OK   ' if ok else 'FAIL ') + what + (': ' + more if more else ''))
    if not ok: failed.append(what)
try:
    wid = until(lambda: next((w['window_id'] for w in call('list_windows', pid=pid).get('windows', []) if w['bounds']['width'] > 500), None), 'its window opened')
    call('set_window_frame', pid=pid, window_id=wid, x=40, y=40, width=1300, height=900)
    want = {'Shop', 'Forum', 'Museum', 'News', 'Library', 'Bread', 'Trips', 'New Tab', *[f.capitalize() for f in FAVORITES]}
    side = until(lambda: (lambda n: n if want <= set(n) else None)(named(elements(), False)), 'the sidebar shows the Space')
    window = next(w['bounds'] for w in call('list_windows', pid=pid)['windows'] if w['window_id'] == wid)
    side_picture = picture('sidebar')
    press('Library'); time.sleep(.8); press('Spaces')
    card = until(lambda: (lambda n: n if want <= set(n) else None)(named(elements(), True)), 'the page shows the card')
    card_picture = picture('page')
    # Everything is measured from the first row; the grid's top is as far above it in both.
    zero = lambda n: (n['News'][0], n['News'][1])
    side = {k: (v[0] - zero(side)[0], v[1] - zero(side)[1], v[2], v[3]) for k, v in side.items()} | {'0': zero(side)}
    card = {k: (v[0] - zero(card)[0], v[1] - zero(card)[1], v[2], v[3]) for k, v in card.items()} | {'0': zero(card)}
    for k in sorted(want, key=lambda k: side[k][1]):
        # (a row in a folder is reached by its own frame in the sidebar and by the whole line on the card; its text is compared below)
        a, b = side[k], card[k]; inside = k in ('Bread', 'Soups', 'Recipes', 'Trips')
        same = abs(a[1] - b[1]) <= 1 and abs(a[3] - b[3]) <= 1 and (inside or (abs(a[0] - b[0]) <= 1 and abs(a[2] - b[2]) <= 1))
        check('%s has the same place and size' % k, same, '' if same else 'sidebar %s, card %s' % (a, b))
    # The pixels: from the grid's top (or the empty card's) to the last row, the column's whole width.
    top = min([side[f.capitalize()][1] for f in FAVORITES] or [-(116 + 44)]); bottom = side['Museum'][1] + side['Museum'][3]; width = int(side['Shop'][2])
    scale = side_picture.size[0] / window['width']
    def column(im, zero):
        x, y = zero[0] - window['x'], zero[1] - window['y']
        return im.crop([round(v * scale) for v in (x - 6, y + top, x + width, y + bottom)])
    a, b = column(side_picture, side['0']), column(card_picture, card['0']); a.save(out + '/column-sidebar.png'); b.save(out + '/column-card.png')
    # What is drawn: each pixel less its own line's backdrop, read just outside the rows.
    def drawn(im):
        edge = im.crop((0, 0, 2, im.size[1])).resize((1, im.size[1])).resize(im.size)
        return ImageChops.subtract(im, edge, 1, 128)
    diff = ImageChops.difference(drawn(a), drawn(b)).convert('L').point(lambda v: 255 if v > 40 else 0); diff.save(out + '/column-difference.png')
    ink = ImageChops.difference(drawn(a), Image.new('RGB', a.size, (128,) * 3)).convert('L').point(lambda v: 255 if v > 24 else 0)
    count = lambda im: sum(1 for v in im.getdata() if v); share = count(diff) / max(1, count(ink))
    check('the pixels are the same', share < .02, '%.1f%% of what is drawn differs%s' % (100 * share, '' if share < .02 else ' around %s (%s/column-difference.png)' % (diff.getbbox(), out)))
finally:
    try: os.kill(pid, signal.SIGTERM)
    except ProcessLookupError: pass
    time.sleep(1); web.shutdown()
    if out != work: shutil.rmtree(work, ignore_errors=True)
sys.exit(1 if failed else 0)
