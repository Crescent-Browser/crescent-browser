#!/usr/bin/env python3
"""headers.py <req.jsonl> : prints the identity headers of every document request the echo server saw, in order, with markers (/__mark?...)."""
import json, sys
KEYS = ['User-Agent', 'Sec-CH-UA', 'Sec-CH-UA-Mobile', 'Sec-CH-UA-Platform', 'Sec-CH-UA-Platform-Version', 'Sec-CH-UA-Full-Version-List', 'Sec-CH-UA-Arch', 'Sec-CH-UA-Bitness', 'Sec-CH-UA-Model', 'Accept-Language', 'Cookie']
for line in open(sys.argv[1]):
    r = json.loads(line)
    h = r['headers']
    if r['path'].startswith('/__mark'):
        print('\n=== MARK', r['path'], '===')
        continue
    if r['path'].startswith('/favicon'):
        continue
    kind = 'document' if h.get('Sec-Fetch-Dest') == 'document' else 'subresource(' + str(h.get('Sec-Fetch-Dest')) + ')'
    print('%s %s%s  [%s] fetch-site=%s' % (r['t'], r['host'], r['path'], kind, h.get('Sec-Fetch-Site')))
    for k in KEYS:
        if k in h: print('    %-30s %s' % (k + ':', h[k]))
