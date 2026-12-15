#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""A test extension with static declarativeNetRequest rulesets (research, not product code).

  python3 -I make_extension.py <out folder> --name <name> --ruleset <id>:<count>[:off] ... [--version 1.0] [--seed 1]
  python3 -I make_extension.py <out folder> --name <name> --file <id>:<rules.json>[:off] ...

Synthetic rules have the shapes real lists convert to (host anchors, paths, a few with initiator domains, a few allows and
multi-domain rules), with pseudo-random words so Chromium's pattern index spreads them like real ones. Rule 1 of every
synthetic ruleset blocks marker-<name>-<id>.test, so a page can tell whether that ruleset is active. `--file` copies ready
made rule files (the converted shared lists) instead.
"""
import argparse
import json
import pathlib
import random
import shutil
import string
import sys

TYPES = [None, None, None, ['script'], ['image'], ['script', 'xmlhttprequest'], ['sub_frame'], ['xmlhttprequest', 'ping']]


def word(rng, low=4, high=11):
    return ''.join(rng.choice(string.ascii_lowercase) for _ in range(rng.randint(low, high)))


def synthetic(name, ruleset, count, rng):
    marker = f'marker-{name}-{ruleset}.test'
    rules = [{'id': 1, 'priority': 1, 'action': {'type': 'block'}, 'condition': {'urlFilter': f'||{marker}^'}}]
    for i in range(2, count + 1):
        pick = rng.random()
        host = f'{word(rng)}{i}.{word(rng)}.example'
        condition = {}
        action = 'block'
        if pick < 0.55:
            condition['urlFilter'] = f'||{host}^'
        elif pick < 0.75:
            condition['urlFilter'] = f'||{host}/{word(rng)}/{word(rng)}.js'
        elif pick < 0.85:
            condition['urlFilter'] = f'/{word(rng)}-{word(rng)}{i}/*'
        elif pick < 0.90:
            condition['urlFilter'] = f'||{host}^'
            condition['initiatorDomains'] = [f'{word(rng)}.example' for _ in range(rng.randint(1, 4))]
        elif pick < 0.95:
            condition['requestDomains'] = [f'{word(rng)}{i}x{k}.example' for k in range(5)]
        else:
            action = 'allow'
            condition['urlFilter'] = f'||{host}/{word(rng)}/'
        types = rng.choice(TYPES)
        if types:
            condition['resourceTypes'] = types
        if rng.random() < 0.3:
            condition['domainType'] = 'thirdParty'
        rules.append({'id': i, 'priority': 2 if action == 'allow' else 1, 'action': {'type': action}, 'condition': condition})
    return rules


def build(out, name, rulesets=(), files=(), version='1.0', seed=1, feedback=False):
    """rulesets: (id, count, enabled); files: (id, path, enabled)."""
    out = pathlib.Path(out)
    shutil.rmtree(out, ignore_errors=True)
    (out / 'rules').mkdir(parents=True)
    resources = []
    total = 0
    for ruleset, count, enabled in rulesets:
        rules = synthetic(name, ruleset, count, random.Random(f'{seed}:{name}:{ruleset}'))
        (out / 'rules' / f'{ruleset}.json').write_text(json.dumps(rules, separators=(',', ':')))
        resources.append({'id': ruleset, 'enabled': enabled, 'path': f'rules/{ruleset}.json'})
        total += count
    for ruleset, path, enabled in files:
        shutil.copyfile(path, out / 'rules' / f'{ruleset}.json')
        resources.append({'id': ruleset, 'enabled': enabled, 'path': f'rules/{ruleset}.json'})
        total += len(json.loads(pathlib.Path(path).read_text()))
    manifest = {'manifest_version': 3, 'name': name, 'version': version, 'description': 'declarativeNetRequest measurement fixture',
                'permissions': ['declarativeNetRequest'] + (['declarativeNetRequestFeedback'] if feedback else []),
                'declarative_net_request': {'rule_resources': resources}}
    if feedback:
        manifest['host_permissions'] = ['<all_urls>']
    (out / 'manifest.json').write_text(json.dumps(manifest, indent=1))
    (out / 'probe.html').write_text('<!doctype html><title>probe</title>')
    return total


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument('out')
    parser.add_argument('--name', required=True)
    parser.add_argument('--version', default='1.0')
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--ruleset', action='append', default=[])
    parser.add_argument('--file', action='append', default=[])
    parser.add_argument('--feedback', action='store_true', help='allow testMatchOutcome (unpacked only)')
    args = parser.parse_args(argv[1:])
    rulesets, files = [], []
    for spec in args.ruleset:
        parts = spec.split(':')
        rulesets.append((parts[0], int(parts[1]), 'off' not in parts[2:]))
    for spec in args.file:
        parts = spec.split(':')
        files.append((parts[0], parts[1], 'off' not in parts[2:]))
    total = build(args.out, args.name, rulesets, files, args.version, args.seed, args.feedback)
    print(json.dumps({'out': args.out, 'rules': total}))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
