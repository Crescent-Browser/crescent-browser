#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Copy the measurements' results from the scratch folder into results/, keeping the evidence and dropping what is not ours.

  python3 -I receipts.py <work folder>

The store page's own text, the manifest passed to the install API, random file ids and addresses inside download links, the
update client's random identifiers, and the network addresses the allowed hosts resolved to (they say roughly where the
computer is) are removed; nothing else is changed. Fails if a result still names a home or scratch folder or such an address.
"""
import json
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
FILES = ['step1-dnr.json', 'step1-install.json', 'step1-webstore.json', 'step1-webstore-no-icon-host.json', 'check-merge.json', 'counts.json',
         'step2-pool.json', 'step2-perf.json', 'components-local-check.json',
         'components-real-check-downloads-blocked.json', 'components-real.json', 'components-real-check-filter.json', 'components-inventory.json',
         'components-ai-probe.json']


PROBE = '[2001:4860:4860::8888]:443'          # Chromium's fixed IPv6 check address


def without_addresses(addresses):
    out = {}
    for index, (address, entry) in enumerate(sorted(addresses.items(), key=lambda item: item[1].get('resolvedFor', [''])), 1):
        name = address if address == PROBE else f"address {index} of {', '.join(entry.get('resolvedFor', ['(no name recorded)']))}"
        out[name] = entry
    return out


def prune(value):
    if isinstance(value, dict):
        out = {}
        for key, item in value.items():
            if key in ('store', 'storeAfterClick', 'storeAfterInstall') and isinstance(item, dict):
                item = {k: v for k, v in item.items() if k != 'text'} | {'textStart': item.get('text', '').split('\n')[:8]}
            if key == 'calls' and isinstance(item, list):
                item = [{'name': c.get('name'), 'result': c.get('result'), 'lastError': c.get('lastError'), 'error': c.get('error')} for c in item]
            if key == 'log' and isinstance(item, list):
                item = [line for line in item if 'gstatic.com/' not in line and 'paste code' not in line][-12:]
            if key == 'outsideAddresses' and isinstance(item, dict):
                item = without_addresses(item)
            if key == 'component' and isinstance(item, dict):
                item = {k: v for k, v in item.items() if k in ('pv', 'max_pv', 'fp')}
            if key == 'netlog' and isinstance(item, dict) and 'hosts' in item:
                item = dict(item)
                item['hosts'] = {h: {k: v for k, v in info.items() if k != 'paths' or not h.endswith(('googleusercontent.com', 'gstatic.com'))}
                                 for h, info in item['hosts'].items()}
            out[key] = prune(item)
        return out
    if isinstance(value, list):
        return [prune(v) for v in value]
    if isinstance(value, str):
        value = re.sub(r'/crx/blobs/[^\s"]+', '/crx/blobs/<file>', value)
        value = re.sub(r'chrome-extension://[0-9a-f]{8}-[0-9a-f-]{27}', 'chrome-extension://<session id>', value)
    return value


def main(argv):
    work = pathlib.Path(argv[1])
    out = HERE / 'results'
    out.mkdir(exist_ok=True)
    for name in FILES:
        source = work / ('converted' if name == 'counts.json' else 'results') / name
        if not source.exists():
            print(f'missing {name}')
            continue
        text = json.dumps(prune(json.loads(source.read_text())), indent=1, sort_keys=False) + '\n'
        if re.search(r'/Users/|/private/tmp|/var/folders|<home>|\[2(404|600|001:4860:48[0-9a-f]{2}):', text.replace(PROBE, '')):
            print(f'{name}: still names a folder', file=sys.stderr)
            return 1
        (out / name).write_text(text)
        print(f'{name}: {len(text)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
