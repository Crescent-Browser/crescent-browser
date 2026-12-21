#!/usr/bin/env python3
"""compare.py <tab-first log> <preview-first log>: the Favorite's tab and its hover preview must send the same identity headers.
The logs are the echo server's, written by two runs of scenario.py (tab first, preview first). Cold: the first document request of each
run (before the site's Accept-CH) must match between the tab of one run and the preview of the other. Warm: the second document
request of each run (after Accept-CH) must match too. Exits 1 on a difference."""
import json, sys
def docs(path):
    out = []
    for line in open(path):
        r = json.loads(line)
        h = r['headers']
        if h.get('Sec-Fetch-Dest') == 'document':
            out.append((r['path'], {k: v for k, v in h.items() if k.startswith('Sec-CH') or k in ('User-Agent', 'Accept-Language')}))
    return out
tab_first, preview_first = docs(sys.argv[1]), docs(sys.argv[2])
ok = True
def same(what, a, b):
    global ok
    good = a == b
    ok &= good
    print(('same     ' if good else 'DIFFERENT'), what)
    if not good:
        for k in sorted(set(a) | set(b)):
            if a.get(k) != b.get(k): print('   %s:\n     %s\n     %s' % (k, a.get(k), b.get(k)))
same('cold: tab (run 1) vs preview (run 2): address', {'path': tab_first[0][0]}, {'path': preview_first[0][0]})
same('cold: tab vs preview: headers', tab_first[0][1], preview_first[0][1])
same('warm: preview (run 1) vs tab (run 2): address', {'path': tab_first[1][0]}, {'path': preview_first[1][0]})
same('warm: preview vs tab: headers', tab_first[1][1], preview_first[1][1])
for key in ('User-Agent', 'Sec-CH-UA', 'Sec-CH-UA-Mobile', 'Sec-CH-UA-Platform'):
    if key not in preview_first[0][1]: ok = False; print('MISSING   %s in the preview' % key)
print('PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
