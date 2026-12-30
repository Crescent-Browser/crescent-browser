#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""A Space's card on the Library's Spaces page against the real sidebar of the same Space, so that the two cannot drift apart.

Starts a throwaway browser with one invented Space (Favorites, pins, an open and a shut folder, open tabs), takes the sidebar's picture and
frames and then the card's, and compares: every tile, title, row and button has the same size and the same place from the first row; and,
line by line, what is drawn on the backdrop is the same (the backdrop is a gradient as tall as its own column, so each picture is read
against its own). There is no allowance for a few pixels: an icon that is missing is a few pixels. What is known to differ is named below
(KNOWN). Among the rows: one that is due, a snoozed one and one that wakes to a folder, a folder in a folder, open and shut, a page that
plays a sound, the red dot, pages that are not loaded drawn dimmer, a split view, a pin with an unread count. And there is no line above the Favorites.

macOS, with cua-driver (it reads windows; nothing is clicked with the pointer) and Pillow:
  /usr/bin/python3 tools/spaces-page-parity.py /path/CrescentQA.app [--look '{"theme":"afterglow","scheme":"light"}'] [--favorites 0..60] [--front Shop|Radio] [--behind] [--out folder]
"""
import argparse, hashlib, http.server, json, os, re, shutil, signal, subprocess, sys, tempfile, threading, time, uuid
from PIL import Image, ImageChops

arg = argparse.ArgumentParser()
arg.add_argument('app'); arg.add_argument('--look'); arg.add_argument('--favorites', type=int, default=6); arg.add_argument('--out')
arg.add_argument('--behind', action='store_true')
arg.add_argument('--front', default='Shop', help='the page in front: Shop, or Radio, which plays')
arg.add_argument('--driver', default=os.path.expanduser('~/.local/bin/cua-driver'))
o = arg.parse_args()
work = tempfile.mkdtemp(prefix='crescent-parity-'); out = o.out or work; os.makedirs(out, exist_ok=True)
uid = lambda s: str(uuid.UUID(hashlib.sha256(s.encode()).hexdigest()[:32], version=4))

TITLES = {'mail': '(2) Mail', 'news': '(3) News', 'chat': '(4) Chat', 'garden': 'Garden and greenhouse notes for the spring', 'museum': 'Museum of the invented history of everything',
          'bread': 'Bread with seeds and a very long name', 'stews': 'Stews that have to wait for the winter'}
CAKES = 'Cakes and other sweet things to bake'
class Site(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        host = (self.headers.get('Host') or 'x').split('.')[0]; name = TITLES.get(host, host.capitalize())
        sound = '<script>a=new AudioContext();o=a.createOscillator();g=a.createGain();g.gain.value=.02;o.connect(g);g.connect(a.destination);o.start()</script>' if host == 'radio' else ''
        body = ('<!doctype html><title>%s</title>%s' % (name, sound)).encode()
        if self.path != '/': self.send_response(404); self.end_headers(); return
        self.send_response(200); self.send_header('content-type', 'text/html'); self.send_header('content-length', str(len(body))); self.end_headers(); self.wfile.write(body)
web = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site); threading.Thread(target=web.serve_forever, daemon=True).start()

FAVORITES = ['mail', 'calendar', 'maps', 'notes', 'music', 'photos', 'weather', 'files', 'board', 'reader', 'video', 'clock']
FAVORITES = (FAVORITES + ['tile%d' % i for i in range(1, o.favorites - len(FAVORITES) + 1)])[:o.favorites]
SPACE, OPEN, SHUT, INNER, DEEP = uid('space'), uid('open'), uid('shut'), uid('inner'), uid('deep')
NOW = int(time.time() * 1000); LATER, PAST = str(NOW + 3 * 3600 * 1000 + 90000), str(NOW - 60000)
pin = lambda site, **more: {'id': uid(site), 'url': 'http://%s.test/' % site, 'space': SPACE, 'title': TITLES.get(site, site.capitalize()), **more}
folder = lambda id, name, shut, before, slot, parent='': {'id': id, 'name': name, 'space_id': SPACE, 'parent_id': parent, 'collapsed': shut, 'before_pin': uid(before) if before else '', 'slot': slot}
crescent = {'onboarding': {'completed': True}, 'auto_archive_hours': 0, 'profile_emoji': '🏠',
            'workspace_registry': {'version': 1, 'spaces': [{'id': SPACE, 'name': 'Home', 'icon': '🏠', **({'look': json.loads(o.look)} if o.look else {})}]},
            'appearance': {'dim_unloaded': True},
            'sidebar_folders': {'version': 1, 'folders': [folder(OPEN, 'Recipes', False, 'library', 2), folder(INNER, CAKES, False, '', 3, OPEN), folder(SHUT, 'Trips', True, '', 3), folder(DEEP, 'Coast', False, '', 1, SHUT)]},
            'kept_pins': [pin(s, favorite=True) for s in FAVORITES] + [pin(s) for s in ('news', 'garden')] + [pin('bread', folder=OPEN), pin('soups', folder=OPEN, snooze=PAST), pin('stews', folder=OPEN, snooze=LATER), pin('tart', folder=INNER),
                          pin('library', snooze=PAST), pin('later', snooze=str(int(LATER) + 3600000)), pin('trains', folder=SHUT), pin('beach', folder=DEEP)]}
os.makedirs(work + '/data/Default'); json.dump({'crescent': crescent}, open(work + '/data/Default/Preferences', 'w'))
subprocess.run(['/usr/bin/open', '-g', '-n', o.app, '--args', '--user-data-dir=' + work + '/data', '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--test-type',
                '--disable-features=MacAppCodeSignClone,SystemNotifications', '--host-resolver-rules=MAP *.test 127.0.0.1:%d, MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost' % web.server_port, '--autoplay-policy=no-user-gesture-required', *['http://%s.test/' % s for s in ('shop', 'forum', 'museum', 'radio', 'chat')]], check=True)

def call(tool, **a):
    # (what one call read can be pressed by another only in the same session)
    if tool in ('get_window_state', 'click', 'run_steps', 'invoke_menu', 'bring_to_front'): a.setdefault('session', 'crescent-parity-%d' % os.getpid())
    r = subprocess.run([o.driver, 'call', tool, json.dumps(a)], capture_output=True, text=True)
    try: return json.loads(r.stdout)
    except ValueError: return {}
def until(f, why, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        v = f()
        if v: return v
        time.sleep(.3)
    raise SystemExit('timed out: ' + (why() if callable(why) else why))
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
        if o.behind: subprocess.run(['open', '-a', 'Finder'])  # (a menu that was used has brought it forward)
        else: call('bring_to_front', pid=pid, window_id=wid)
        time.sleep(.6)
        call('get_window_state', pid=pid, window_id=wid, include_accessibility_tree=False, screenshot_out_file=path); im = Image.open(path).convert('RGB')
        k = im.size[0] / next(w['bounds']['width'] for w in call('list_windows', pid=pid)['windows'] if w['window_id'] == wid)
        front = any(r > 200 and g < 130 for r, g, _ in im.crop([round(v * k) for v in (10, 14, 34, 38)]).getdata())
        if front != o.behind: return im
    raise SystemExit('the window was not %s for the picture' % ('behind' if o.behind else 'in front'))
def press(name): return call('run_steps', pid=pid, window_id=wid, steps=[{'click': {'role': 'button', 'name': name}}])
def press_tab(site):
    r = call('get_window_state', pid=pid, window_id=wid, full_output=True, include_screenshot=False, max_elements=900, timeout_ms=6000)
    token = next((e['element_token'] for e in r.get('elements') or [] if e.get('role') == 'AXRadioButton' and (e.get('label') or e.get('title') or '').split(' - ')[0] == site), None)
    if not token: raise SystemExit('no tab ' + site)
    if 'refusal' in call('click', pid=pid, window_id=wid, element_token=token): raise SystemExit('the driver did not press ' + site)
box = lambda f: (f['x'], f['y'], f['w'], f['h'])

# What each element is called in the sidebar and on the card, by one name for both. (A tab's name goes on with its state: "Radio - Audio playing", "Soups, due".)
def named(all, card):
    got, buttons = {}, []
    for role, name, f in all:
        if not f: continue
        m = re.match(r'(?:Open Favorite|Open pin|Open tab|Open snoozed tab|Collapse folder|Expand folder): (.*)$', name)
        if m: key = m[1].split(',')[0]
        elif 'Snoozed tabs, ' in name: key = 'Snoozed'
        elif name in ('New Tab', 'Space options: Home'): key = name
        elif name == ('Archive This Tab' if card else 'Close'): key = 'its button'
        else: key = name.split(' - ')[0] if role == 'AXRadioButton' and not card else None
        if key == 'its button' and card: buttons.append(box(f))
        elif key: got.setdefault(key, box(f))
    # (every row of the card has its button, drawn or not)
    front = got.get(o.front)
    if front and buttons: got['its button'] = min(buttons, key=lambda b: abs(b[1] - front[1]))
    return got

INSIDE = (TITLES['bread'], 'Soups', 'Tart', CAKES, 'Recipes', 'Trips', 'Snoozed', TITLES['stews'], 'Later')
failed = []
def check(what, ok, more=''):
    print(('OK   ' if ok else 'FAIL ') + what + (': ' + more if more else ''))
    if not ok: failed.append(what)
try:
    wid = until(lambda: next((w['window_id'] for w in call('list_windows', pid=pid).get('windows', []) if w['bounds']['width'] > 500), None), 'its window opened')
    call('set_window_frame', pid=pid, window_id=wid, x=8, y=32, width=1300, height=1040)
    title = lambda site: TITLES.get(site, site.capitalize())
    rows = ['News', 'Garden', 'Recipes', 'Bread', 'Soups', CAKES, 'Tart', 'Trips', 'Library', 'Snoozed', 'Stews', 'Later', 'New Tab', 'Shop', 'Museum', 'Radio', 'Chat'][:-3 if o.favorites > 20 else -1 if o.favorites > 8 else None]  # (with more Favorites the last ones are under the footer)
    want = {title(r.lower()) if r.lower() in TITLES else r for r in rows} | {title(f) for f in FAVORITES} | {'Space options: Home', 'its button'}
    # (a card shows five rows of Favorites and scrolls the rest, where the sidebar shows them all: then only their order is compared, and the rows under them)
    many = len(FAVORITES) > 20
    # A split view: the page in front and a new one, and another page is in front again.
    until(lambda: want - {'its button'} <= set(named(elements(), False)), lambda: 'the sidebar shows the Space, but for %s; it has %s' % (sorted(want - {'its button'} - set(named(elements(), False))), sorted(set(named(elements(), False)))))
    press_tab('Forum'); time.sleep(.8); 
    def split():
        if any('Right view' in n for _, n, _ in elements()): return True
        call('invoke_menu', pid=pid, path=['Tab', 'Add Tab to New Split View']); time.sleep(1.5)
    until(split, 'a split view was made'); press_tab(o.front); time.sleep(1.5)
    side = until(lambda: (lambda n: n if want <= set(n) else None)(named(elements(), False)), 'the sidebar shows the Space')
    window = next(w['bounds'] for w in call('list_windows', pid=pid)['windows'] if w['window_id'] == wid)
    said = [n for _, n, _ in elements()]
    check('a page plays a sound', any(n.startswith('Radio') and 'laying' in n for n in said), '' if any('laying' in n for n in said) else str([n for n in said if 'Radio' in n]))
    side_picture = picture('sidebar')
    press('Library'); time.sleep(.8); press('Spaces')
    card = until(lambda: (lambda n: n if want <= set(n) else None)(named(elements(), True)), 'the page shows the card')
    card_picture = picture('page')
    # Everything is measured from the first row; the grid's top is as far above it in both.
    first = TITLES['news']
    zero = lambda n: (n[first][0], n[first][1])
    side = {k: (v[0] - zero(side)[0], v[1] - zero(side)[1], v[2], v[3]) for k, v in side.items()} | {'0': zero(side)}
    card = {k: (v[0] - zero(card)[0], v[1] - zero(card)[1], v[2], v[3]) for k, v in card.items()} | {'0': zero(card)}
    middle = lambda f: (f[0] + f[2] / 2, f[1] + f[3] / 2)
    if many:
        for where, names in (('sidebar', side), ('card', card)):
            tiles = sorted((title(f) for f in FAVORITES), key=lambda k: (round(names[k][1]), names[k][0])); check('the Favorites are in their order (%s)' % where, tiles == [title(f) for f in FAVORITES], str(tiles))
        want -= {title(f) for f in FAVORITES}; FAVORITES = []
    for k in sorted(want, key=lambda k: side[k][1]):
        a, b = side[k], card[k]
        # (a button is as large as it can be hit, which its own middle says; a row in a folder is reached by its own frame in the sidebar and by the whole line on the card; its text is compared below)
        if k in ('its button', 'Space options: Home'): same = max(abs(p - q) for p, q in zip(middle(a), middle(b))) <= 1
        else: same = abs(a[1] - b[1]) <= 1 and abs(a[3] - b[3]) <= 1 and (k in INSIDE or (abs(a[0] - b[0]) <= 1 and abs(a[2] - b[2]) <= 1))
        check('%s has the same place and size' % k, same, '' if same else 'sidebar %s, card %s' % (a, b))
    # The pixels: from the grid's top (or the empty card's) to the last row, the column's whole width and what a folder's row goes further.
    top = min([side[title(f)][1] for f in FAVORITES] or [-44 if many else -(116 + 44)]); bottom = max(side[k][1] + side[k][3] for k in want); width = int(side['Shop'][2]) + 4
    scale = side_picture.size[0] / window['width']
    def column(im, zero):
        x, y = zero[0] - window['x'], zero[1] - window['y']
        return im.crop([round(v * scale) for v in (x - 6, y + top, x + width, y + bottom)])
    a, b = column(side_picture, side['0']), column(card_picture, card['0']); a.save(out + '/column-sidebar.png'); b.save(out + '/column-card.png')
    # What is drawn: each pixel less its own line's backdrop, read just outside the rows.
    def drawn(im):
        edge = im.crop((0, 0, 2, im.size[1])).resize((1, im.size[1])).resize(im.size)
        return ImageChops.subtract(im, edge, 1, 128)
    r, g, b2 = ImageChops.difference(drawn(a), drawn(b)).split(); diff = ImageChops.lighter(ImageChops.lighter(r, g), b2).point(lambda v: 255 if v > 30 else 0)
    if not o.favorites and not many:   # KNOWN: the sidebar's hint has an "x", a card's has none
        diff.paste(0, [round(v * scale) for v in (6 + width - 30, 0, 6 + width, 30)])
    diff.save(out + '/column-difference.png')
    # Row by row, and what is between them (the title, the lines, the split view).
    lines = sorted({0, bottom - top} | {round(side[k][1] - top + d) for k in want - {'its button'} for d in (0, side[k][3])})
    called = lambda y0, y1: next((k for k in want - {'its button'} if side[k][1] - top <= y0 and y1 <= side[k][1] - top + side[k][3]), 'between %d and %d' % (y0, y1))
    for y0, y1 in zip(lines, lines[1:]):
        part = diff.crop((0, round(y0 * scale), diff.size[0], round(y1 * scale))); n = sum(1 for v in part.getdata() if v)
        if y1 > y0: check('%s is drawn the same' % called(y0, y1), n <= 3, '' if n <= 3 else '%d pixels, x %d to %d (%s/column-difference.png)' % (n, part.getbbox()[0] / scale - 6, part.getbbox()[2] / scale - 6, out))
    # No line across: between the window buttons' row and the Favorites (Chromium has one there, under its own buttons; hidden since 2026-12-23), or above the cards.
    def across(im, x0, x1, y0, y1):
        im = im.convert('RGB'); far = lambda p, q: max(abs(a - b) for a, b in zip(p, q)) > 6; xs = range(round(x0 * scale), round(x1 * scale), 4)
        return [round(y / scale) for y in range(round(y0 * scale) + 2, round(y1 * scale) - 2)
                if sum(far(im.getpixel((x, y)), im.getpixel((x, y - 2))) and far(im.getpixel((x, y)), im.getpixel((x, y + 2))) for x in xs) > len(xs) * .8]
    left, over = side['0'][0] - window['x'], side['0'][1] - window['y'] + top
    for what, found in (('between the window buttons and the Favorites', across(side_picture, left + 2, left + width - 6, 34, over)),
                        ('above the cards', across(card_picture, 8, card['0'][0] - window['x'] + width, 0, card['0'][1] - window['y'] + top - 12))):
        check('no line %s' % what, not found, 'at y %s' % found if found else '')
finally:
    try: os.kill(pid, signal.SIGTERM)
    except ProcessLookupError: pass
    time.sleep(1); web.shutdown()
    if out != work: shutil.rmtree(work, ignore_errors=True)
sys.exit(1 if failed else 0)
