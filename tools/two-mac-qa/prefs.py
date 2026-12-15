#!/usr/bin/env python3
# Copyright 2026 Crescent Authors. MIT License.
"""Print the non-secret `crescent.*` preferences of a test Profile (Local State and Default/Preferences), one `file:path value` per line.

    python3 -I tools/two-mac-qa/prefs.py <profile-dir>

Keys whose path looks secret (token, secret, key, password, session, cookie, credential, code) and theme/appearance keys are skipped, and every value is cut to 60 characters.
Read-only; use it to see which setup state a Profile is in (for example that the Hub reservation or the join pause is set).
"""
import glob
import json
import sys

SKIP = ('token', 'secret', 'key', 'password', 'session', 'cookie', 'credential', 'code', 'theme', 'appearance')


def walk(value, path):
    if isinstance(value, dict):
        for name, inner in value.items():
            yield from walk(inner, f'{path}.{name}')
    elif not any(word in path.lower() for word in SKIP):
        yield path, json.dumps(value)[:60]


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: prefs.py <profile-dir>')
    root = sys.argv[1]
    for name in [f'{root}/Local State'] + glob.glob(f'{root}/Default/Preferences'):
        try:
            with open(name) as handle:
                data = json.load(handle)
        except (OSError, ValueError) as error:
            print(name, error)
            continue
        prefix = 'LocalState' if name.endswith('Local State') else 'Profile'
        for path, value in walk(data.get('crescent', {}), f'{prefix}:crescent'):
            print(path, value)


main()
