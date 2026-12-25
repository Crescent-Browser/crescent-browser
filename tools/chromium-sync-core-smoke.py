#!/usr/bin/env python3
"""Run the sync core, command layer and Hub host test suites built with Chromium's compiler, libc++, BoringSSL, SQLite and network stack.

The same sources and tests CMake runs (native/core/sync, native/core/command) are GN targets in chromium/crescent/BUILD.gn, together with the browser's own
parts of the Hub host (the SQLite store, the HTTP listener) and their tests: the store and the listener on their own, and the end-to-end scenarios with the
desktop on them. This builds the group (unless --no-build) and runs each binary: it must exit 0 and, where it counts checks, report none failed. Synthetic data
only; no browser, Profile or network outside loopback.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
out = root / '.cache/chromium/src/out/Crescent'
SUITES = ('phone_sync_smoke', 'phone_sync_collect_smoke', 'phone_sync_snooze_smoke', 'phone_sync_delete_smoke', 'prefs_on_disk_smoke', 'profile_delete_smoke', 'content_blocking_smoke', 'sync_network_smoke', 'vpn_route_smoke', 'sync_header_smoke', 'sync_vectors_smoke', 'sync_core_smoke', 'sync_desktop_smoke', 'sync_publisher_smoke', 'sync_apply_smoke', 'sync_link_smoke', 'sync_two_desktop_smoke', 'sync_observer_smoke', 'sync_theme_smoke', 'sync_record_smoke', 'sync_entry_smoke', 'sync_entry_rows_smoke', 'sync_config_link_smoke', 'sync_dev_record_smoke', 'config_link_smoke', 'sync_icon_smoke', 'theme_sync_smoke', 'site_icon_store_smoke', 'sync_hub_move_smoke', 'sync_hosting_smoke', 'sync_hosting_move_smoke', 'sync_sweep_smoke', 'hub_move_smoke', 'hub_move_hosted_smoke', 'hosted_move_smoke', 'plan_end_smoke', 'plan_end_text_smoke', 'hosted_follow_smoke', 'keychain_retry_smoke', 'hosted_move_text_smoke', 'hub_chip_smoke', 'theme_popover_smoke', 'mac_sync_smoke', 'sync_capi_smoke', 'sync_e2e_smoke', 'command_layer_smoke', 'snapshot_smoke',
          'sync_store_smoke', 'sync_http_host_smoke', 'sync_host_e2e_smoke', 'sync_sealed_store_smoke', 'sync_hub_service_smoke')
if sys.platform != 'win32':  # fs_smoke (the file layer, native/core/fs) and config_sync_files_smoke, config_entries_smoke and sync_entry_files_smoke (which use it) are GN targets where there is POSIX, as in chromium/crescent/BUILD.gn: sync_core_smokes builds it there
    SUITES += ('fs_smoke', 'config_sync_files_smoke', 'config_entries_smoke', 'sync_entry_files_smoke', 'sync_entry_tables_smoke', 'sync_entry_modes_smoke', 'sync_entry_hosts_smoke')
if sys.platform == 'darwin':  # the GN target exists on macOS only: it needs the system's mDNS responder and /usr/bin/dns-sd
    SUITES += ('sync_bonjour_smoke', 'sync_desktop_replica_smoke')

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--no-build', action='store_true', help='Run the binaries already in out/Crescent')
args = parser.parse_args()
if not args.no_build:
    subprocess.run([sys.executable, str(root / 'tools/stage-chromium.py')], check=True)
    subprocess.run([sys.executable, str(root / 'tools/build-chromium.py'), '--target', 'sync_core_smokes'], check=True)
env = dict(os.environ, CRESCENT_VECTORS_DIR=str(root / 'packages/protocol/vectors'), CRESCENT_SYNC_TEST_DIR=str(root / 'native/core/sync/test'))
total = 0
failed = []  # every suite runs: one that fails says nothing about the others
for name in SUITES:
    binary = out / name
    if not binary.is_file():
        sys.exit(f'{name} is not built; run without --no-build')
    run = subprocess.run([str(binary)], env=env, capture_output=True, text=True, timeout=900)
    last = (run.stdout.strip().splitlines() or [''])[-1]
    counted = re.fullmatch(r'(\d+) checks, 0 failures', last)
    if run.returncode != 0 or not (counted or last == 'sync header test passed'):
        print(run.stdout[-2000:], run.stderr[-2000:], sep='\n')
        failed.append(name)
        print(f'FAIL {name}: exit {run.returncode}: {last}')
        continue
    total += int(counted.group(1)) if counted else 0
    print(f'{name}: {last}')
if failed:
    sys.exit(f'{len(failed)} of {len(SUITES)} suites failed: ' + ', '.join(failed))
print(f'SYNC_CORE_CHROMIUM_SMOKES_PASS ({len(SUITES)} suites, {total} checks; Chromium clang, libc++, BoringSSL, SQLite, net)')
