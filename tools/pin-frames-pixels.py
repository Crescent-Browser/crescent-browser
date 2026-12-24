#!/usr/bin/env python3
"""Compares the row's own pixels from frame to frame (the frames report only sees where rows are).

  tools/pin-frames-pixels.py bench.json pictures-dir [scenario [iteration]]

Reads what `--crescent-sidebar-bench-frames=<dir>` wrote next to the bench output (pictures named <scenario>-<iteration>-<ms>.png, this window's
sidebar only) and, for the page the command was about, the mean colour of its row in each frame it is wholly in view, against the same
in the last frame (the row at rest). The row must look like itself all the way: a fill lost while it glides (a backdrop painted over it) or
a flash at the start or the end shows as a distance above the limit. Exits 1 when one does.
"""
import glob, json, re, sys
from PIL import Image

LIMIT = 16


def mean(im, box):
    px = im.crop(box).convert('RGB')
    data = list(px.getdata())
    return tuple(sum(c[i] for c in data) / len(data) for i in range(3))


def main():
    bench, directory = sys.argv[1], sys.argv[2]
    only_scenario = sys.argv[3] if len(sys.argv) > 3 else None
    only_iteration = int(sys.argv[4]) if len(sys.argv) > 4 else None
    data = json.load(open(bench))
    failed = False
    for scenario, samples in data['scenarios'].items():
        if only_scenario and scenario != only_scenario:
            continue
        for sample in samples:
            rec = sample.get('recording')
            if not rec or (only_iteration is not None and sample.get('iteration') != only_iteration):
                continue
            pics = {}
            for f in glob.glob('%s/%s-%d-*.png' % (directory, scenario, sample['iteration'])):
                pics[int(re.search(r'-(\d+)\.png$', f).group(1))] = f
            if not pics:
                continue
            rows = []
            for fr in rec['frames']:
                if fr['kind'] != 'main':
                    continue
                row = next((t for t in fr['tabs'] if sample['target'] in t['n']), None)
                if not row or row.get('t'):
                    continue
                near = min(pics, key=lambda ms: abs(ms - fr['t']))
                if abs(near - fr['t']) > 12:
                    continue
                rows.append((fr['t'], row, pics[near]))
            if len(rows) < 3:
                continue
            def colour(item):
                _, row, path = item
                im = Image.open(path)
                scale = im.width / 300.0
                x, y, w, h = [v * scale for v in (row['x'], row['y'], row['w'], row['h'])]
                if y < 0 or y + h > im.height:
                    return None
                return mean(im, (int(x + 6 * scale), int(y + 4 * scale), int(x + w - 44 * scale), int(y + h - 4 * scale)))
            last = colour(rows[-1])
            if last is None:
                continue
            worst, worst_at = 0, None
            for item in rows:
                c = colour(item)
                if c is None:
                    continue
                d = sum(abs(a - b) for a, b in zip(c, last)) / 3
                if d > worst:
                    worst, worst_at = d, item[0]
            ok = worst <= LIMIT
            failed |= not ok
            print('%s #%d %s: %d frames, row colour at most %.1f from its colour at rest (frame %s ms) %s' % (
                scenario, sample['iteration'], sample['target'], len(rows), worst, 'n/a' if worst_at is None else round(worst_at), 'ok' if ok else 'FAIL'))
    sys.exit(1 if failed else 0)


main()
