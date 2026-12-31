#!/usr/bin/env python3
"""Write native/core/update/pinned_keys.h from release/update-signing-keys.json (the keys the browser pins).

  python3 -B tools/update_pinned_keys_header.py --write    rewrite the header
  python3 -B tools/update_pinned_keys_header.py --check    exit 1 unless the header is what the key file produces

The key file is the one source: tools/release reads it to sign and verify, and the browser compiles the header in. The C++ test of
native/core/update checks the same thing against the key file, and refuses the conformance vectors' throwaway keys.
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KEYS = ROOT / 'release/update-signing-keys.json'
HEADER = ROOT / 'native/core/update/pinned_keys.h'

TEMPLATE = '''// Copyright 2026 Crescent Authors. MIT License.
// The update signing keys this browser pins, from release/update-signing-keys.json. Written by
// `python3 -B tools/update_pinned_keys_header.py --write`: do not edit it by hand. A test holds it to the JSON file and refuses any of the
// conformance vectors' throwaway keys.
#pragma once

namespace crescent::update {

struct PinnedKeyText {
  const char* key_id;
  const char* public_key;  // canonical base64 of the 32-byte key
  bool active;    // false: retired
  bool required;  // active, and no update is trusted without its signature
};
inline constexpr PinnedKeyText kPinnedKeyTexts[] = {
%s};

}  // namespace crescent::update
'''


def render():
    data = json.loads(KEYS.read_text())
    flag = {True: 'true', False: 'false'}
    rows = ''.join('    {"%s", "%s", %s, %s},\n' % (k['keyId'], k['publicKey'], flag[k['status'] != 'retired'], flag[k['status'] == 'required'])
                   for k in data['keys'])
    return TEMPLATE % rows


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--write', action='store_true')
    mode.add_argument('--check', action='store_true')
    args = parser.parse_args()
    text = render()
    if args.write:
        HEADER.write_text(text)
        return 0
    if HEADER.read_text() != text:
        print('native/core/update/pinned_keys.h is not what release/update-signing-keys.json produces: run --write', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
