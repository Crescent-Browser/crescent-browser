#!/usr/bin/env python3
"""Writes chromium/crescent/defaults/keybindings.reference.toml from the command registry (native/core/config/command_registry_table.h).

    python3 tools/keybindings_reference.py            # write the file
    python3 tools/keybindings_reference.py --check    # fail (exit 1) when the file is out of date, the registry breaks its rules, a released id
                                                      # changed (command_ids.lock) or a browser command has no id

The registry is C++, so this builds its test (native/core/config/test/command_registry_test.cc), which writes or checks the file, in a temporary folder
with $CXX, c++, clang++ or g++. ctest runs the same check (crescent_config_command_registry).
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / 'native/core/config'
SOURCES = ('command_registry.cc', 'value.cc', 'numeric.cc', 'parser.cc', 'toml_lines.cc', 'serialize.cc', 'test/command_registry_test.cc')
OUTPUT = ROOT / 'chromium/crescent/defaults/keybindings.reference.toml'
# What the check reads besides the file, as ctest passes it (CMakeLists.txt).
CHECKED = (CORE / 'command_ids.lock', ROOT / 'chromium/crescent/sidebar_commands.h', ROOT / 'chromium/crescent/command_bar.cc')


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--check', action='store_true', help='change nothing; fail when the file is out of date')
    args = parser.parse_args()
    compiler = os.environ.get('CXX') or next((name for name in ('c++', 'clang++', 'g++') if shutil.which(name)), None)
    if not compiler:
        print('No C++ compiler found; set CXX.', file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix='crescent-keys-') as folder:
        program = Path(folder) / 'command_registry_test'
        build = subprocess.run([compiler, '-std=c++20', '-I', str(ROOT), *(str(CORE / name) for name in SOURCES), '-o', str(program)])
        if build.returncode:
            return 2
        return subprocess.run([str(program), str(OUTPUT), *(map(str, CHECKED) if args.check else ['--write'])]).returncode


if __name__ == '__main__':
    sys.exit(main())
