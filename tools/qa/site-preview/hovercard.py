#!/usr/bin/env python3
"""hovercard.py <app dir> <name> <port>: a Favorite with a hover preview shows the preview and no tab hover card; a Favorite with none (news.example) and a pinned row keep their card.
Window screenshots only (never the whole desktop): the main window, with the preview's and the card's own windows pasted over it where they are."""
import subprocess, sys, time, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cua import *
from PIL import Image
appdir, name, port = sys.argv[1:4]
TOOLS = os.path.dirname(os.path.abspath(__file__))
urls = 'https://mail.google.com/mail/u/1/#inbox,https://news.example/page,https://github.com/org/repo,https://www.notion.so/page'
out = subprocess.run([TOOLS + '/launch.sh', appdir, name, port, '4', urls], capture_output=True, text=True).stdout.strip().split('\n')
pid = int(out[-1]); time.sleep(8)
main = main_window(pid); wid = main['window_id']; ox, oy = main['bounds']['x'], main['bounds']['y']
for n in (0, 1):
    click_name(pid, wid, 'p%04ds0 Bench pin - Pinned' % n); time.sleep(2)
click_name(pid, wid, 't0000s0 Bench today'); time.sleep(1)
def windows_shot(label):
    base = SHOTS + '/%s_main.png' % label
    shot(pid, wid, base)
    img = Image.open(base).convert('RGB')
    others = [w for w in windows(pid) if w['window_id'] != wid and w['bounds']['width'] > 60 and w['bounds']['height'] > 40]
    for w in others:
        p = SHOTS + '/%s_w%d.png' % (label, w['window_id'])
        shot(pid, w['window_id'], p)
        try:
            part = Image.open(p).convert('RGB')
            part = part.resize((int(w['bounds']['width']), int(w['bounds']['height'])))  # the capture may be at another scale than points
            img.paste(part, (int(w['bounds']['x'] - ox), int(w['bounds']['y'] - oy)))
        except Exception as e: print('paste', e)
        os.remove(p)
    img.save(SHOTS + '/%s.png' % label); os.remove(base)
    print(label, 'windows besides the main one:', [(w['bounds']['width'], w['bounds']['height']) for w in others])
def hover(x, y, wait):
    move(900, 700); time.sleep(1.2); move(x, y); time.sleep(0.3); move(x + 2, y + 2); time.sleep(wait)
hover(77, 123, 6); windows_shot(name + '_preview_favorite')      # mail: has a preview
hover(132, 123, 4); windows_shot(name + '_nopreview_favorite')   # news.example: no preview
move(900, 700); time.sleep(1)
subprocess.run([TOOLS + '/quit.sh', port, str(pid)])
