#!/usr/bin/env python3
"""Tests for the parts of tools/benchmark_browser.py that need no browser. Every macOS call is replaced by FakeHost."""
import argparse
import base64
import collections
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import benchmark_browser as bench  # noqa: E402
import make_bench_pages as pages  # noqa: E402

PS = """
  1     0  1000 /sbin/launchd
 10     1  2048 /Apps/Crescent Browser.app/Contents/MacOS/Crescent Browser --flag
 11    10  4096 /Apps/Crescent Browser Helper (Renderer) --type=renderer
 12    10  1024 /Apps/Crescent Browser Helper (GPU) --type=gpu-process
 13    11   512 /Apps/Crescent Browser Helper (Renderer) --type=renderer --nested
 20     1  9999 /Applications/Other.app/Contents/MacOS/Other
 garbage line
 21     x   100 not numeric
"""

EXE = '/Apps/Crescent Browser.app/Contents/MacOS/Crescent Browser'
HELPER = '/Apps/Crescent Browser.app/Contents/Frameworks/Crescent Browser Framework.framework/Helpers/Crescent Browser Helper'
TREE_PS = f"""
  1     0  1000 /sbin/launchd
100     1 200000 {EXE} --user-data-dir=/tmp/run/user-data --remote-debugging-port=9
101   100 100000 {HELPER} (GPU).app/Contents/MacOS/Crescent Browser Helper (GPU) --type=gpu-process --seatbelt
102   100  20000 {HELPER}.app/Contents/MacOS/Crescent Browser Helper --type=utility --utility-sub-type=network.mojom.NetworkService
103   100  10000 {HELPER}.app/Contents/MacOS/Crescent Browser Helper --type=utility --utility-sub-type=storage.mojom.StorageService
104   100  30000 {HELPER} (Renderer).app/Contents/MacOS/Crescent Browser Helper (Renderer) --type=renderer --renderer-client-id=5
105   100  30000 {HELPER} (Renderer).app/Contents/MacOS/Crescent Browser Helper (Renderer) --type=renderer --renderer-client-id=6
106   100   8000 /Apps/chrome_crashpad_handler --monitor-self --database=/tmp/x
200     1 300000 {EXE} --user-data-dir=/tmp/owner/Library/Application Support/Crescent
"""


def usage(footprint_kib, lifetime_kib=None, start=1, exited=0):
    return {'phys_footprint': footprint_kib * 1024, 'lifetime_max_phys_footprint': (lifetime_kib or footprint_kib) * 1024,
            'proc_start_abstime': start, 'proc_exit_abstime': exited, 'resident_size': 0}


MEMORY_SYSCTL = """kern.memorystatus_vm_pressure_level: 1
vm.swapusage: total = 3072.00M  used = 2015.31M  free = 1056.69M  (encrypted)
vm.page_free_count: 110291
hw.pagesize: 16384
"""
PMSET_THERM_CLEAN = """Note: No thermal warning level has been recorded
Note: No performance warning level has been recorded
Note: No CPU power status has been recorded
"""
PMSET_THERM_WARNING = """2026-11-27 09:00:00 +0800 Thermal Warning Level notification
\tThermal warning level set to 2.
Note: No performance warning level has been recorded
"""
PMSET_THERM_LIMITED = """Note: No thermal warning level has been recorded
Note: No performance warning level has been recorded
2026-11-27 09:00:00 +0800 CPU Power notify
\tCPU_Scheduler_Limit \t= 100
\tCPU_Available_CPUs \t= 12
\tCPU_Speed_Limit \t= 80
"""
PMSET_G = """System-wide power settings:
Currently in use:
 standby              0
 sleep                0 (sleep prevented by someapp, otherapp)
 displaysleep         10 (display sleep prevented by someapp)
 lowpowermode         1
 womp                 1
"""
PMSET_BATT = """Now drawing from 'AC Power'
"""
TMUTIL_IDLE = """Backup session status:
{
    ClientID = "com.apple.backupd";
    Percent = "-1";
    Running = 0;
}
"""
TMUTIL_RUNNING = """Backup session status:
{
    BackupPhase = Copying;
    ClientID = "com.apple.backupd";
    DateOfStateChange = "2026-11-27 01:00:00 +0000";
    DestinationID = "00000000-0000-0000-0000-000000000000";
    DestinationMountPoint = "/Volumes/Someone's Backup";
    Percent = "0.25";
    Running = 1;
    Stopping = 0;
}
"""
MDUTIL_ON = "/:\n\tIndexing enabled. \n"
MDUTIL_OFF = "/:\n\tIndexing disabled.\n"
PS_COMM = """  0.0 launchd
 12.5 mds_stores
  3.0 mds
  1.5 mdworker_shared
 40.0 Crescent Browser
"""


def ioreg(uid, locked=None, on_console=True, console_locked=False, others=()):
    user = {'kCGSSessionUserIDKey': uid, 'kCGSSessionOnConsoleKey': on_console, 'kCGSSessionUserNameKey': 'someone'}
    if locked is not None:
        user['CGSSessionScreenIsLocked'] = locked
    users = [user] + [{'kCGSSessionUserIDKey': other, 'kCGSSessionOnConsoleKey': not on_console} for other in others]
    return plistlib.dumps({'IOConsoleLocked': console_locked, 'IOConsoleUsers': users}).decode()


class FakeHost:
    """Canned answers for every MacHost method."""

    def __init__(self, ps=TREE_PS, rusage=None, outputs=None, display=None, uid=None):
        self.ps_text = ps
        self.usage = rusage if rusage is not None else {}
        self.outputs = {
            ('pmset', '-g', 'therm'): PMSET_THERM_CLEAN, ('pmset', '-g'): PMSET_G, ('pmset', '-g', 'batt'): PMSET_BATT,
            ('tmutil', 'status'): TMUTIL_IDLE, ('mdutil', '-s', '/'): MDUTIL_ON, ('ps', '-axco', 'pcpu=,comm='): PS_COMM,
            ('ioreg', '-n', 'Root', '-d1', '-a'): ioreg(os.getuid(), locked=None),
            tuple(bench.MEMORY_SYSCTLS): MEMORY_SYSCTL,
        }
        self.outputs.update(outputs or {})
        self.display_info = display or {'asleep': False, 'count': 1, 'main_scale': 2.0, 'refresh_hz': 60.0}
        self.footprint_calls = []

    def run(self, command, timeout=30):
        return self.outputs.get(tuple(command), '')

    def ps(self):
        return self.ps_text

    def rusage(self, pid):
        return self.usage.get(pid, {'error': 'ESRCH'})

    def display(self):
        return dict(self.display_info)

    def developer_tools(self):
        return 'denied'

    def load_average(self):
        return [1.5, 1.2, 1.0]

    def footprint_total(self, pids, scratch):
        self.footprint_calls.append(list(pids))
        return {'total_mib': 321.5, 'errors': 0, 'per_pid_kib': {pid: 1 for pid in pids}}

    def abs_now(self):
        return 0

    def abs_to_ms(self, ticks):
        return ticks / 1e6


def clean_conditions(**changes):
    conditions = {'screen_locked': False, 'on_console': True,
                  'display': {'asleep': False, 'count': 1, 'main_scale': 2.0, 'refresh_hz': 60.0},
                  'thermal': {'warning': False}, 'time_machine': {'running': False, 'phase': None},
                  'memory': {'pressure': 'normal'}}
    conditions.update(changes)
    return conditions


def clean_state(**changes):
    state = {'machine_memory': {'before': {'pressure': 'normal', 'swap_used_mib': 100.0, 'screen_locked': False},
                                'after': {'pressure': 'normal', 'swap_used_mib': 100.0, 'screen_locked': False}},
             'renderer_check': {'renderers': 3, 'live_tabs': 2, 'spare': 1, 'ok': True}, 'page_hidden': False}
    state.update(changes)
    return state


def clean_run(**changes):
    run = bench.new_run('exec')
    run.update({'conditions': {'before': clean_conditions(), 'after': clean_conditions()}, 'debug_endpoint_ms': 230.0,
                'memory_first_window': clean_state(), 'pages_served': {'bench0.test': 1}})
    run.update(changes)
    return run


@contextlib.contextmanager
def patched(**names):
    """Replace module attributes of benchmark_browser for a test (os_kill means os.kill as the module sees it)."""
    saved = {}
    for name, value in names.items():
        owner, attribute = (bench.os, 'kill') if name == 'os_kill' else (bench, name)
        saved[(owner, attribute)] = getattr(owner, attribute)
        setattr(owner, attribute, value)
    try:
        yield
    finally:
        for (owner, attribute), value in saved.items():
            setattr(owner, attribute, value)


class ProcessTests(unittest.TestCase):
    def test_parse_ps_keeps_only_well_formed_lines(self):
        table = bench.parse_ps(PS)
        self.assertEqual(sorted(table), [1, 10, 11, 12, 13, 20])
        self.assertEqual(table[11], (10, 4096, '/Apps/Crescent Browser Helper (Renderer) --type=renderer'))

    def test_tree_is_the_root_and_its_descendants_only(self):
        table = bench.parse_ps(PS)
        self.assertEqual(sorted(bench.tree_of(table, 10)), [10, 11, 12, 13])
        self.assertEqual(bench.tree_of(table, 999), [])

    def test_tree_memory_sums_the_tree(self):
        memory = bench.tree_memory(10, run=lambda *a, **k: PS)
        self.assertEqual(memory, {'processes': 4, 'rss_mib': round((2048 + 4096 + 1024 + 512) / 1024, 1)})

    def test_ps_never_truncates_command_lines(self):
        self.assertIn('-axww', bench.PS_COMMAND)

    def test_classification_covers_every_row_of_the_memory_plan(self):
        rows = [
            (f'{EXE} --user-data-dir=/x', True, 'browser'),
            (f'{HELPER} --type=gpu-process --seatbelt-client=1', False, 'gpu'),
            (f'{HELPER} --type=utility --utility-sub-type=network.mojom.NetworkService --lang=en', False, 'network_storage'),
            (f'{HELPER} --type=utility --utility-sub-type=storage.mojom.StorageService', False, 'network_storage'),
            (f'{HELPER} --type=utility --utility-sub-type=audio.mojom.AudioService', False, 'utility'),
            (f'{HELPER} --type=utility', False, 'utility'),
            (f'{HELPER} (Renderer) --type=renderer --renderer-client-id=4', False, 'renderer'),
            (f'{HELPER} (Renderer) --type=renderer --extension-process --renderer-client-id=7', False, 'extension'),
            ('/x/chrome_crashpad_handler --monitor-self --database=/y', False, 'other'),
            (f'{HELPER} --type=crashpad-handler', False, 'other'),
            (f'{HELPER} --type=rendererish', False, 'other'),
        ]
        for command, is_root, expected in rows:
            with self.subTest(command=command):
                self.assertEqual(bench.classify(command, is_root), expected)

    def test_the_helper_name_does_not_decide_the_type(self):
        self.assertEqual(bench.classify(f'{HELPER} (Renderer) --type=gpu-process', False), 'gpu')

    def test_open_finds_only_its_own_browser_by_its_user_data_folder(self):
        table = bench.parse_ps(TREE_PS)
        self.assertEqual(bench.find_launched(table, '/tmp/run/user-data'), 100)
        self.assertIsNone(bench.find_launched(table, '/tmp/other-run/user-data'))
        self.assertIsNone(bench.find_launched(table, '/tmp/run/user'))  # a prefix is not the token

    def test_open_finds_a_translocated_browser_started_after_the_launch(self):
        translocated = ('/private/var/folders/xy/T/AppTranslocation/0A1B/d/Crescent Browser.app/Contents/MacOS/'
                        'Crescent Browser')
        table = bench.parse_ps(f'''
  1     0  1000 /sbin/launchd
300     1 200000 {translocated} --user-data-dir=/tmp/run/user-data --remote-debugging-port=9
301   300  1000 {HELPER} --type=renderer --user-data-dir=/tmp/run/user-data
302     1 200000 {EXE} --user-data-dir=/tmp/run/user-data
''')
        host = FakeHost(rusage={300: usage(1, start=50), 301: usage(1, start=51), 302: usage(1, start=5)})
        # 302 carries the token but started before the launch (abs time 10): never this run's browser.
        self.assertEqual(bench.find_launched(table, '/tmp/run/user-data', host, not_before=10), 300)
        host.usage[300] = usage(1, start=5)
        self.assertIsNone(bench.find_launched(table, '/tmp/run/user-data', host, not_before=10))


class FootprintTests(unittest.TestCase):
    def test_rusage_v4_layout_matches_the_header(self):
        self.assertEqual(bench.RUSAGE_V4_SIZE, 16 + 35 * 8)
        values = list(range(1, 36))
        raw = struct.pack(bench.RUSAGE_V4_FORMAT, b'u' * 16, *values) + b'\0' * 8
        parsed = bench.parse_rusage_v4(raw)
        self.assertEqual(parsed['user_time'], 1)
        self.assertEqual(parsed['resident_size'], 7)
        self.assertEqual(parsed['phys_footprint'], 8)
        self.assertEqual(parsed['proc_start_abstime'], 9)
        self.assertEqual(parsed['lifetime_max_phys_footprint'], 29)
        self.assertEqual(parsed['billed_energy'], 32)
        self.assertEqual(parsed['runnable_time'], 35)

    def test_footprint_json_gives_the_deduplicated_total(self):
        data = {'unit': 'byte', 'bytes per unit': 1, 'total footprint': 3 * 1048576,
                'processes': [{'name': 'a', 'pid': 7, 'footprint': 2 * 1048576}, {'name': 'b', 'pid': 8, 'footprint': 2 * 1048576}],
                'errors': ['one'], 'shared': []}
        parsed = bench.parse_footprint_json(data)
        self.assertEqual(parsed['total_mib'], 3.0)
        self.assertEqual(parsed['per_pid_kib'], {7: 2048, 8: 2048})
        self.assertEqual(parsed['errors'], 1)
        self.assertEqual(bench.parse_footprint_json({'bytes per unit': 4096, 'total footprint': 256})['total_mib'], 1.0)

    def host(self):
        return FakeHost(rusage={100: usage(200000, 250000, start=11), 101: usage(90000, start=12),
                                102: usage(15000, start=13), 103: usage(8000, start=14), 104: usage(25000, start=15),
                                105: usage(26000, start=16), 106: {'error': 'EPERM'}, 200: usage(999999)})

    def test_processes_are_the_started_tree_with_footprints_and_eperm_recorded(self):
        seen = {}
        processes = bench.read_processes(self.host(), 100, seen)
        self.assertEqual(sorted(p['pid'] for p in processes), [100, 101, 102, 103, 104, 105, 106])
        kinds = {p['pid']: p['type'] for p in processes}
        self.assertEqual(kinds, {100: 'browser', 101: 'gpu', 102: 'network_storage', 103: 'network_storage',
                                 104: 'renderer', 105: 'renderer', 106: 'other'})
        crash = next(p for p in processes if p['pid'] == 106)
        self.assertEqual(crash['error'], 'EPERM')
        self.assertEqual(seen, {100: 11, 101: 12, 102: 13, 103: 14, 104: 15, 105: 16})

    def test_state_sums_footprints_takes_medians_and_checks_renderers(self):
        host = self.host()
        first = bench.read_processes(host, 100, {})
        host.usage[104] = usage(35000, start=15)
        second = bench.read_processes(host, 100, {})
        host.usage[104] = usage(45000, start=15)
        third = bench.read_processes(host, 100, {})
        state = bench.summarize_state([first, second, third], {'live_tabs': 1, 'other_contents': [],
                                                                'target_types': {'page': 1}})
        base = 200000 + 90000 + 15000 + 8000 + 26000
        self.assertEqual(state['samples_footprint_mib'], [round((base + v) / 1024, 1) for v in (25000, 35000, 45000)])
        self.assertEqual(state['footprint_mib'], round((base + 35000) / 1024, 1))
        self.assertEqual(state['processes'], 7)
        self.assertEqual(state['rss_mib'], round((200000 + 100000 + 20000 + 10000 + 30000 + 30000 + 8000) / 1024, 1))
        self.assertEqual(state['by_type']['network_storage'], {'processes': 2, 'footprint_mib': round(23000 / 1024, 1),
                                                               'rss_mib': round(30000 / 1024, 1)})
        self.assertEqual(state['by_type']['renderer']['footprint_mib'], round((26000 + 35000) / 1024, 1))
        self.assertEqual(state['unreadable'], [{'pid': 106, 'type': 'other', 'error': 'EPERM'}])
        self.assertEqual(state['lifetime_max_footprint_mib'], round((base + 50000 + 45000 - 26000 + 26000) / 1024, 1))
        self.assertEqual(state['renderer_check'], {'method': bench.WEAK_CHECK, 'renderers': 2, 'live_tabs': 1,
                                                   'other_contents': 0, 'spare': 1, 'ok': True})
        self.assertIn('not a peak of the total', state['lifetime_max_footprint_note'])

    def test_renderer_count_must_be_live_tabs_plus_at_most_one_spare(self):
        renderers = [{'type': 'renderer'}] * 3 + [{'type': 'extension'}, {'type': 'gpu'}]
        self.assertTrue(bench.renderer_check(renderers, 3)['ok'])
        self.assertTrue(bench.renderer_check(renderers, 2)['ok'])
        self.assertFalse(bench.renderer_check(renderers, 1)['ok'])
        self.assertFalse(bench.renderer_check(renderers, 4)['ok'])
        self.assertIsNone(bench.renderer_check(renderers, None)['ok'])
        self.assertTrue(bench.renderer_check(renderers, 1, other_contents=1)['ok'])
        self.assertFalse(bench.renderer_check(renderers, 1, other_contents=3)['ok'])

    def test_extension_contents_are_not_counted_against_renderers(self):
        # An extension background page runs in a process classified `extension`: counting it made the spare negative.
        targets = [{'type': 'page', 'url': 'http://bench0.test:9/'},
                   {'type': 'background_page', 'url': 'chrome-extension://abc/background.html'},
                   {'type': 'other', 'url': 'chrome-extension://abc/offscreen.html'},
                   {'type': 'page', 'url': 'chrome-extension://abc/options.html'},
                   {'type': 'browser_ui', 'url': 'chrome://omnibox-popup.top-chrome/'}]
        census = bench.target_census(targets)
        self.assertEqual((census['live_tabs'], census['other_contents']), (1, ['chrome://omnibox-popup.top-chrome']))
        processes = [{'type': 'renderer'}] * 3 + [{'type': 'extension'}]
        check = bench.renderer_check(processes, census['live_tabs'], len(census['other_contents']))
        self.assertEqual((check['spare'], check['ok']), (1, True))

    def test_the_census_counts_live_tabs_and_contents_outside_tabs(self):
        targets = [{'type': 'page', 'url': 'http://bench0.test:9/'}, {'type': 'page', 'url': 'http://bench1.test:9/'},
                   {'type': 'page', 'url': 'chrome://discards/'}, {'type': 'browser_ui', 'url': 'chrome://tab-search.top-chrome/x?y'},
                   {'type': 'service_worker', 'url': 'https://example.com/sw.js'}, {'type': 'iframe', 'url': 'about:blank'}]
        census = bench.target_census(targets, discarded={'http://bench1.test:9/'})
        self.assertEqual(census, {'live_tabs': 1, 'other_contents': ['chrome://tab-search.top-chrome'],
                                  'target_types': {'browser_ui': 1, 'iframe': 1, 'page': 3, 'service_worker': 1}})

    def test_measure_state_records_memory_before_and_after_and_deduplicates(self):
        host = self.host()
        options = argparse.Namespace(settle=300, samples=6, sample_interval=10, dedup=True)
        sleeps = []
        census = {'live_tabs': 2, 'other_contents': [], 'target_types': {'page': 2}}
        state = bench.measure_state(host, 100, options, {}, lambda: census, '/tmp', sleep=sleeps.append)
        self.assertEqual(sleeps, [300] + [10] * 5)
        self.assertEqual(len(state['samples_footprint_mib']), 6)
        self.assertEqual(state['dedup_total_mib'], 321.5)
        self.assertNotIn('dedup_note', state)
        self.assertEqual([sorted(c) for c in host.footprint_calls], [[100, 101, 102, 103, 104, 105, 106]])
        self.assertEqual(state['machine_memory']['before']['pressure'], 'normal')
        self.assertEqual(state['machine_memory']['after']['swap_used_mib'], 2015.31)
        self.assertEqual(state['live_tabs'], 2)

    def test_a_partial_or_failed_footprint_total_is_never_kept(self):
        pids = [100, 101, 102]
        self.assertEqual(bench.dedup_total({'total_mib': 9.0, 'errors': 0, 'per_pid_kib': {100: 1, 101: 1, 102: 1}}, pids),
                         (9.0, None))
        total, note = bench.dedup_total({'total_mib': 9.0, 'errors': 2, 'per_pid_kib': {100: 1, 101: 1, 102: 1}}, pids)
        self.assertIsNone(total)
        self.assertIn('2 errors', note)
        total, note = bench.dedup_total({'total_mib': 6.0, 'errors': 0, 'per_pid_kib': {100: 1, 101: 1}}, pids)
        self.assertIsNone(total)
        self.assertIn('covered 2 of the 3', note)
        total, note = bench.dedup_total({'total_mib': 7.0, 'errors': 0, 'per_pid_kib': {100: 1, 101: 1, 102: 1, 7: 1}},
                                        pids)
        self.assertIsNone(total)
        self.assertIn('1 others', note)
        self.assertEqual(bench.dedup_total({'error': 'footprint is not available'}, pids), (None, 'footprint is not available'))

    def test_measure_state_leaves_a_partial_total_out_of_the_state(self):
        host = self.host()
        host.footprint_total = lambda pids, scratch: {'total_mib': 50.0, 'errors': 0, 'per_pid_kib': {100: 1}}
        options = argparse.Namespace(settle=0, samples=1, sample_interval=0, dedup=True)
        census = {'live_tabs': 2, 'other_contents': [], 'target_types': {}}
        state = bench.measure_state(host, 100, options, {}, lambda: census, '/tmp', sleep=lambda s: None)
        self.assertIsNone(state['dedup_total_mib'])
        self.assertIn('left out', state['dedup_note'])


class StopTests(unittest.TestCase):
    def test_only_the_exact_processes_seen_are_stopped(self):
        host = FakeHost(rusage={100: usage(1, start=11, exited=99), 101: usage(1, start=12), 102: usage(1, start=999),
                                103: {'error': 'EPERM'}})
        killed = []
        real_kill, real_wait = bench.os.kill, bench.wait_for
        bench.os.kill = lambda pid, sig: killed.append(pid)
        bench.wait_for = lambda predicate, timeout, step=0.02: (None, None)
        try:
            # 101 is still the helper this run saw; 102's pid now belongs to another process; 103 is another user's.
            stopped = bench.stop_browser(host, None, 100, {100: 11, 101: 12, 102: 13, 103: 14})
        finally:
            bench.os.kill, bench.wait_for = real_kill, real_wait
        self.assertEqual(killed, [101])
        self.assertEqual(stopped['leftover_helpers_stopped'], 1)

    def test_sigterm_goes_to_a_live_root_and_nothing_else(self):
        host = FakeHost(rusage={100: usage(1, start=11), 101: usage(1, start=12)})
        signals = []

        def kill(pid, sig):
            signals.append((pid, sig))
            if (pid, sig) == (100, bench.signal.SIGTERM):  # the browser quits, and takes its helper with it
                host.usage[100] = usage(1, start=11, exited=99)
                host.usage[101] = {'error': 'ESRCH'}
        with patched(os_kill=kill, STOP_TIMEOUT_S=2, HELPER_WAIT_S=0.5):
            stopped = bench.stop_browser(host, None, 100, {100: 11, 101: 12}, endpoint_answers=lambda: False)
        self.assertEqual(signals, [(100, bench.signal.SIGTERM)])
        self.assertEqual(stopped, {'how': 'SIGTERM to the browser found by its user-data folder',
                                   'leftover_helpers_stopped': 0, 'browser_may_still_run': False})

    def test_a_root_that_ignores_sigterm_gets_sigkill(self):
        host = FakeHost(rusage={100: usage(1, start=11)})
        signals = []
        with patched(os_kill=lambda pid, sig: signals.append((pid, sig)), STOP_TIMEOUT_S=0.2, HELPER_WAIT_S=0.1):
            stopped = bench.stop_browser(host, None, 100, {100: 11})
        self.assertEqual(signals, [(100, bench.signal.SIGTERM), (100, bench.signal.SIGKILL)])
        self.assertTrue(stopped['how'].endswith('then SIGKILL'))
        self.assertTrue(stopped['browser_may_still_run'])  # it is still there: nothing shows it stopped

    def test_an_unfound_browser_is_closed_over_devtools_or_reported(self):
        state = {'up': True}

        def close():
            state['up'] = False
            raise bench.DevToolsError('the browser closed the DevTools connection')
        with patched(STOP_TIMEOUT_S=1, HELPER_WAIT_S=0.1):
            stopped = bench.stop_browser(FakeHost(), None, None, {}, close, lambda: state['up'])
            self.assertEqual((stopped['how'], stopped['browser_may_still_run']),
                             ('Browser.close over the debugging endpoint (the pid was never found)', False))
            stubborn = bench.stop_browser(FakeHost(), None, None, {}, lambda: None, lambda: True)
        self.assertTrue(stubborn['browser_may_still_run'])


HISTOGRAMS = [
    {'name': 'Startup.LoadTime.ProcessCreateToApplicationStart', 'count': 1, 'sum': 41,
     'buckets': [{'low': 40, 'high': 44, 'count': 1}]},
    {'name': 'Startup.LoadTime.ApplicationStartToChromeMain', 'count': 1, 'sum': 0, 'buckets': []},
    {'name': 'Startup.BrowserMessageLoopStartTime', 'count': 1, 'sum': 120, 'buckets': [{'low': 110, 'high': 130, 'count': 1}]},
    {'name': 'Startup.BrowserWindowDisplay', 'count': 1, 'sum': 187, 'buckets': [{'low': 180, 'high': 200, 'count': 1}]},
    {'name': 'Startup.BrowserWindow.FirstPaint', 'count': 1, 'sum': 210, 'buckets': []},
    {'name': 'Startup.CreateFirstProfile', 'count': 1, 'sum': 33, 'buckets': []},
    {'name': 'Startup.BrowserMessageLoopStartHardFaultCount', 'count': 1, 'sum': 2, 'buckets': []},
    {'name': 'Startup.Temperature', 'count': 1, 'sum': 1, 'buckets': [{'low': 1, 'high': 2, 'count': 1}]},
    {'name': 'Startup.FirstWebContents.FinishReason', 'count': 1, 'sum': 6, 'buckets': [{'low': 6, 'high': 7, 'count': 1}]},
    {'name': 'Startup.SomethingElse', 'count': 1, 'sum': 5, 'buckets': []},
]


class HistogramTests(unittest.TestCase):
    def test_exact_sums_and_the_figure_from_process_creation(self):
        parsed = bench.parse_histograms(HISTOGRAMS)
        self.assertEqual(parsed['process_create_to_application_start_ms'], 41)
        display = parsed['histograms']['Startup.BrowserWindowDisplay']
        self.assertEqual(display['value'], 187)
        self.assertEqual(display['from_process_create_ms'], 187 + 41)
        self.assertEqual(parsed['histograms']['Startup.BrowserWindow.FirstPaint']['from_process_create_ms'], 251)
        self.assertEqual(parsed['histograms']['Startup.BrowserMessageLoopStartTime']['from_process_create_ms'], 161)
        self.assertEqual(parsed['histograms']['Startup.LoadTime.ApplicationStartToChromeMain']['from_process_create_ms'], 41)

    def test_durations_and_counts_are_not_moved_to_process_creation(self):
        parsed = bench.parse_histograms(HISTOGRAMS)
        self.assertNotIn('from_process_create_ms', parsed['histograms']['Startup.CreateFirstProfile'])
        self.assertNotIn('from_process_create_ms', parsed['histograms']['Startup.BrowserMessageLoopStartHardFaultCount'])
        self.assertNotIn('Startup.SomethingElse', parsed['histograms'])

    def test_a_missing_histogram_is_data_and_the_first_run_name_is_an_alternative(self):
        parsed = bench.parse_histograms(HISTOGRAMS)
        self.assertEqual(sorted(parsed['missing']), ['Startup.BrowserWindowFirstPaintHardFaultCount',
                                                     'Startup.FirstWebContents.NonEmptyPaint3'])
        self.assertEqual(parsed['first_web_contents_finish_reason'], 'abandoned: no initially visible content')
        self.assertEqual(parsed['temperature'], 'warm')
        first_run = [dict(h, name='Startup.BrowserMessageLoopStartTime.FirstRun') if h['name'] ==
                     'Startup.BrowserMessageLoopStartTime' else h for h in HISTOGRAMS]
        parsed = bench.parse_histograms(first_run)
        self.assertNotIn('Startup.BrowserMessageLoopStartTime', parsed['missing'])
        self.assertEqual(parsed['histograms']['Startup.BrowserMessageLoopStartTime.FirstRun']['from_process_create_ms'], 161)
        empty = bench.parse_histograms([])
        self.assertEqual(empty['missing'], list(bench.STARTUP_HISTOGRAMS))
        self.assertIsNone(empty['temperature'])

    def test_no_exact_value_without_a_single_sample_or_without_process_creation(self):
        several = [dict(h, count=2, sum=400) if h['name'] == 'Startup.BrowserWindowDisplay' else h for h in HISTOGRAMS]
        entry = bench.parse_histograms(several)['histograms']['Startup.BrowserWindowDisplay']
        self.assertIsNone(entry['value'])
        self.assertEqual(entry['mean'], 200)
        self.assertIsNone(entry['from_process_create_ms'])
        without = [h for h in HISTOGRAMS if h['name'] != bench.PROCESS_CREATE_TO_APPLICATION_START]
        parsed = bench.parse_histograms(without)
        self.assertIsNone(parsed['histograms']['Startup.BrowserWindowDisplay']['from_process_create_ms'])
        self.assertIn(bench.PROCESS_CREATE_TO_APPLICATION_START, parsed['missing'])

    def test_the_names_the_startup_plan_lists_are_read(self):
        for name in ('Startup.CreateFirstProfile', 'Startup.BrowserMessageLoopStartTime',
                     'Startup.BrowserMessageLoopStartTime.FirstRun', 'Startup.BrowserWindowDisplay',
                     'Startup.BrowserWindow.FirstPaint', 'Startup.FirstWebContents.NonEmptyPaint3',
                     'Startup.BrowserMessageLoopStartHardFaultCount', 'Startup.Temperature',
                     bench.PROCESS_CREATE_TO_APPLICATION_START):
            self.assertIn(name, bench.STARTUP_HISTOGRAMS)


class ConditionTests(unittest.TestCase):
    def test_thermal_state(self):
        # Apple silicon prints only notes: no level was printed, so the state is unverified, not "no warning".
        self.assertEqual(bench.parse_pmset_therm(PMSET_THERM_CLEAN),
                         {'thermal_warning_level': None, 'performance_warning_level': None, 'cpu_speed_limit': None,
                          'warning': None, 'raw': ['Note: No thermal warning level has been recorded',
                                                   'Note: No performance warning level has been recorded',
                                                   'Note: No CPU power status has been recorded']})
        intel = bench.parse_pmset_therm(PMSET_THERM_LIMITED.replace('= 80', '= 100'))
        self.assertEqual((intel['cpu_speed_limit'], intel['warning']), (100, False))
        warning = bench.parse_pmset_therm(PMSET_THERM_WARNING)
        self.assertEqual(warning['thermal_warning_level'], 2)
        self.assertTrue(warning['warning'])
        limited = bench.parse_pmset_therm(PMSET_THERM_LIMITED)
        self.assertEqual(limited['cpu_speed_limit'], 80)
        self.assertTrue(limited['warning'])
        self.assertIsNone(bench.parse_pmset_therm('')['warning'])

    def test_an_unrecognised_thermal_output_is_unverified(self):
        run = clean_run(conditions={'before': clean_conditions(thermal=bench.parse_pmset_therm(PMSET_THERM_CLEAN)),
                                    'after': clean_conditions()})
        self.assertEqual(bench.invalid_reasons(run), [])
        self.assertEqual(bench.unverified(run), ['thermal state'])

    def test_power_settings_keep_only_the_numbers(self):
        self.assertTrue(bench.parse_pmset_settings(PMSET_G))
        self.assertFalse(bench.parse_pmset_settings(PMSET_G.replace('lowpowermode         1', 'lowpowermode         0')))
        self.assertIsNone(bench.parse_pmset_settings(''))
        self.assertEqual(bench.parse_pmset_batt(PMSET_BATT), 'AC Power')
        self.assertEqual(bench.parse_pmset_batt("Now drawing from 'Battery Power'\n -InternalBattery-0"), 'Battery Power')

    def test_time_machine_running_or_not_without_destinations(self):
        self.assertEqual(bench.parse_tmutil_status(TMUTIL_IDLE), {'running': False, 'phase': None})
        running = bench.parse_tmutil_status(TMUTIL_RUNNING)
        self.assertEqual(running, {'running': True, 'phase': 'Copying'})
        self.assertNotIn('Volumes', json.dumps(running))
        self.assertIsNone(bench.parse_tmutil_status('tmutil: error')['running'])

    def test_spotlight(self):
        self.assertTrue(bench.parse_mdutil(MDUTIL_ON))
        self.assertFalse(bench.parse_mdutil(MDUTIL_OFF))
        self.assertIsNone(bench.parse_mdutil('Error: unknown volume'))
        processes = bench.parse_ps_comm(PS_COMM)
        self.assertEqual(processes['mds_cpu_percent'], 17.0)
        self.assertFalse(processes['voiceover'])
        self.assertTrue(bench.parse_ps_comm(PS_COMM + '  0.1 VoiceOver\n')['voiceover'])

    def test_memory_pressure_swap_and_free(self):
        memory = bench.memory_from_sysctl(bench.parse_sysctl(MEMORY_SYSCTL))
        self.assertEqual(memory, {'pressure_level': 1, 'pressure': 'normal', 'swap_used_mib': 2015.31,
                                  'swap_total_mib': 3072.0, 'free_mib': round(110291 * 16384 / 1048576, 1)})
        warn = bench.memory_from_sysctl(bench.parse_sysctl(MEMORY_SYSCTL.replace('level: 1', 'level: 4')))
        self.assertEqual(warn['pressure'], 'critical')
        self.assertIsNone(bench.memory_from_sysctl({})['pressure'])

    def test_screen_lock_and_console_from_ioreg(self):
        uid = 501
        self.assertEqual(bench.parse_ioreg_root(ioreg(uid), uid), {'screen_locked': False, 'on_console': True})
        self.assertTrue(bench.parse_ioreg_root(ioreg(uid, locked=True), uid)['screen_locked'])
        self.assertTrue(bench.parse_ioreg_root(ioreg(uid, console_locked=True), uid)['screen_locked'])
        self.assertFalse(bench.parse_ioreg_root(ioreg(uid, on_console=False, others=(502,)), uid)['on_console'])
        self.assertEqual(bench.parse_ioreg_root(ioreg(502), uid), {'screen_locked': None, 'on_console': None})
        self.assertEqual(bench.parse_ioreg_root('not a plist', uid), {'screen_locked': None, 'on_console': None})
        self.assertNotIn('someone', json.dumps(bench.parse_ioreg_root(ioreg(uid), uid)))

    def test_read_conditions_puts_it_together(self):
        conditions = bench.read_conditions(FakeHost())
        self.assertFalse(conditions['screen_locked'])
        self.assertTrue(conditions['on_console'])
        self.assertTrue(conditions['low_power_mode'])
        self.assertEqual(conditions['power_source'], 'AC Power')
        self.assertFalse(conditions['time_machine']['running'])
        self.assertEqual(conditions['spotlight'], {'indexing_enabled': True, 'mds_cpu_percent': 17.0})
        self.assertEqual(conditions['developer_tools'], 'denied')
        self.assertEqual(conditions['display']['main_scale'], 2.0)
        self.assertEqual(conditions['memory']['pressure'], 'normal')
        self.assertIsNone(conditions['thermal']['warning'])
        self.assertNotIn('someapp', json.dumps(conditions))


class ValidityTests(unittest.TestCase):
    def test_a_clean_run_is_valid(self):
        run = clean_run()
        self.assertEqual(bench.invalid_reasons(run), [])
        self.assertEqual(bench.unverified(run), [])

    def assertInvalid(self, run, fragment, **kwargs):
        reasons = bench.invalid_reasons(run, **kwargs)
        self.assertTrue(any(fragment in r for r in reasons), reasons)

    def test_each_rule_marks_the_run_invalid(self):
        self.assertInvalid(clean_run(conditions={'before': clean_conditions(screen_locked=True), 'after': clean_conditions()}),
                           'screen locked (before)')
        self.assertInvalid(clean_run(conditions={'before': clean_conditions(), 'after': clean_conditions(on_console=False)}),
                           'not on the console')
        asleep = clean_conditions(display={'asleep': True, 'main_scale': 2.0})
        self.assertInvalid(clean_run(conditions={'before': asleep, 'after': clean_conditions()}), 'display asleep')
        hot = clean_conditions(thermal={'warning': True})
        self.assertInvalid(clean_run(conditions={'before': clean_conditions(), 'after': hot}), 'thermal warning (after)')
        backup = clean_conditions(time_machine={'running': True})
        self.assertInvalid(clean_run(conditions={'before': backup, 'after': clean_conditions()}), 'Time Machine')
        self.assertInvalid(clean_run(), 'display scale 2.0 differs', reference_scale=1.0)
        self.assertEqual(bench.invalid_reasons(clean_run(), reference_scale=2.0), [])

    def test_memory_rules_per_state(self):
        pressure = clean_state(machine_memory={'before': {'pressure': 'normal', 'swap_used_mib': 1.0},
                                               'after': {'pressure': 'warn', 'swap_used_mib': 1.0}})
        self.assertInvalid(clean_run(memory_with_tabs=pressure), 'memory pressure warn (memory_with_tabs, after)')
        swap = clean_state(machine_memory={'before': {'pressure': 'normal', 'swap_used_mib': 100.0},
                                           'after': {'pressure': 'normal', 'swap_used_mib': 100.5}})
        self.assertInvalid(clean_run(memory_after_discard=swap), 'swap grew by 0.5 MiB (memory_after_discard)')
        shrink = clean_state(machine_memory={'before': {'pressure': 'normal', 'swap_used_mib': 100.0},
                                             'after': {'pressure': 'normal', 'swap_used_mib': 99.0}})
        self.assertEqual(bench.invalid_reasons(clean_run(memory_with_tabs=shrink)), [])
        locked = clean_state(machine_memory={'before': {'pressure': 'normal', 'screen_locked': True}, 'after': {}})
        self.assertInvalid(clean_run(memory_first_window=locked), 'screen locked (memory_first_window, before)')
        self.assertInvalid(clean_run(memory_with_tabs=clean_state(page_hidden=True)), 'page hidden (memory_with_tabs)')
        renderers = clean_state(renderer_check={'renderers': 5, 'live_tabs': 3, 'other_contents': 0, 'spare': 2,
                                                'ok': False})
        self.assertInvalid(clean_run(memory_with_tabs=renderers), '5 renderers for 3 live tabs and 0 other contents')

    def test_a_shared_renderer_marks_the_state_invalid(self):
        strong = clean_state(renderer_check={'method': bench.STRONG_CHECK, 'renderers': 4, 'renderers_with_bench_pages': 1,
                                             'bench_main_frames': 2, 'live_bench_tabs': 2, 'shared_renderers': 1,
                                             'ok': False})
        self.assertInvalid(clean_run(memory_with_tabs=strong), '1 renderers host more than one benchmark page')

    def test_a_browser_that_may_still_run_marks_the_run_invalid(self):
        run = clean_run(stop={'how': 'x', 'leftover_helpers_stopped': 0, 'browser_may_still_run': True, 'note': 'y'})
        self.assertInvalid(run, 'may still be running')
        self.assertEqual(bench.invalid_reasons(clean_run(stop={'browser_may_still_run': False})), [])

    def test_failures_are_marked_not_dropped(self):
        self.assertInvalid(clean_run(debug_endpoint_ms=None), 'never answered')
        self.assertInvalid(clean_run(pages_served={'bench0.test': 1, 'bench1.test': 0}), 'pages not served: bench1.test')
        self.assertInvalid(clean_run(error='RuntimeError: boom'), 'run failed: RuntimeError: boom')

    def test_unknown_conditions_are_unverified_not_invalid(self):
        unknown = clean_conditions(screen_locked=None, thermal={'warning': None}, time_machine={'running': None})
        run = clean_run(conditions={'before': unknown, 'after': clean_conditions()})
        self.assertEqual(bench.invalid_reasons(run), [])
        self.assertEqual(bench.unverified(run), ['Time Machine', 'screen lock', 'thermal state'])


class OrderAndStatisticsTests(unittest.TestCase):
    DATA = [1, 2, 3, 4, 100]

    def test_abab_order(self):
        self.assertEqual(bench.alternate(['A', 'B'], 3), ['A', 'B', 'A', 'B', 'A', 'B'])
        self.assertEqual(bench.alternate(['A'], 3), ['A', 'A', 'A'])
        self.assertEqual(bench.alternate(['A', 'B'], 0), [])

    def test_median_iqr_minimum_and_mad_on_fixed_data(self):
        summary = bench.summarize(self.DATA, resamples=200)
        self.assertEqual(summary['median'], 3)
        self.assertEqual((summary['q1'], summary['q3'], summary['iqr']), (2, 4, 2))
        self.assertEqual(summary['min'], 1)
        self.assertEqual(summary['max'], 100)
        self.assertEqual(summary['mad'], 1)
        self.assertEqual(bench.quantile([10, 20, 30, 40], 0.25), 17.5)
        self.assertEqual(bench.quantile([10, 20, 30, 40], 0.75), 32.5)
        self.assertEqual(bench.quantile([10, 20, 30, 40], 0.9), 37.0)
        even = bench.summarize([6, 1, 5, 2, 4, 3], resamples=10)
        self.assertEqual((even['median'], even['q1'], even['q3'], even['iqr']), (3.5, 2.25, 4.75, 2.5))
        self.assertEqual(bench.mad([5, 5, 5]), 0)
        self.assertEqual(bench.summarize([])['n'], 0)

    def test_the_bootstrap_is_seeded_and_deterministic(self):
        data = [230, 234, 231, 229, 240, 236, 233, 228, 232, 260]
        first = bench.bootstrap_median_ci(data, seed=0, resamples=2000)
        self.assertEqual(first, bench.bootstrap_median_ci(data, seed=0, resamples=2000))
        self.assertEqual(first, [230.0, 236.5])  # fixed: random.random() keeps its sequence for an integer seed
        self.assertLessEqual(first[0], 232.5)
        self.assertGreaterEqual(first[1], 232.5)
        self.assertNotEqual(bench.bootstrap_median_ci(data, seed=1, resamples=50),
                            bench.bootstrap_median_ci(data, seed=2, resamples=50))
        self.assertEqual(bench.bootstrap_median_ci([7], resamples=10), [7, 7])
        self.assertEqual(bench.bootstrap_difference_ci([1, 1, 1], [3, 3, 3], resamples=20), [2, 2])

    def test_a_difference_is_real_only_above_five_percent_and_three_mads(self):
        a = [100, 101, 99, 100, 102, 98]
        self.assertFalse(bench.compare(a, [104, 105, 103, 104, 106, 102])['real'])  # 4% < 5%
        verdict = bench.compare(a, [106, 107, 105, 106, 108, 104])
        self.assertTrue(verdict['real'])  # 6% > 5% and > 3 x MAD (3)
        self.assertEqual(verdict['threshold'], 5.0)
        self.assertEqual(verdict['difference'], 6)
        self.assertEqual(verdict['difference_pct'], 6.0)
        noisy = [100, 120, 80, 100, 130, 70]
        verdict = bench.compare(noisy, [i + 20 for i in noisy])
        self.assertEqual(verdict['threshold'], 3 * 20)  # MAD 20: 3 x MAD beats 5%
        self.assertFalse(verdict['real'])
        self.assertFalse(verdict['enough_runs'])
        self.assertTrue(bench.compare(a * 5, [106] * 30)['enough_runs'])
        self.assertIsNone(bench.compare([1], [2, 3])['real'])
        self.assertEqual(bench.compare(a, [104, 105, 103, 104, 106, 102])['verdict'], 'within noise')
        self.assertEqual(bench.compare(a, [106, 107, 105, 106, 108, 104])['verdict'], 'real')

    def test_zero_spread(self):
        same = bench.compare([0, 0, 0], [0, 0, 0])
        self.assertEqual((same['real'], same['verdict'], same['threshold']), (False, 'no difference', 0))
        zero_vs_one = bench.compare([0, 0, 0], [1, 1, 1])
        self.assertEqual((zero_vs_one['real'], zero_vs_one['verdict']), (True, 'real (zero spread)'))
        self.assertEqual(bench.compare([100] * 4, [110] * 4)['verdict'], 'real (zero spread)')
        self.assertEqual(bench.compare([100] * 4, [103] * 4)['verdict'], 'within noise')  # zero spread, under 5%
        self.assertEqual(bench.compare([5, 6, 7], [5, 6, 7])['verdict'], 'no difference')

    def test_the_mad_is_unscaled_and_says_so(self):
        self.assertEqual(bench.mad([1, 2, 3, 4, 100]), 1)  # scaled it would be 1.4826
        method = bench.method_block(options(), 3, False)['statistics']
        self.assertIn('MAD UNSCALED', method)
        self.assertIn('not multiplied by 1.4826', method)
        self.assertIn('UNSCALED', bench.__doc__)

    def test_unchecked_runs_are_never_the_sole_basis_of_a_verdict(self):
        a, b = [230, 231, 232], [300, 301, 302]
        only = bench.compare(a, b, unchecked=(3, 0))
        self.assertIsNone(only['real'])
        self.assertTrue(only['verdict'].startswith('not judged'))
        self.assertIn('screen locked', only['note'])
        mixed = bench.compare(a, b, unchecked=(1, 0))
        self.assertTrue(mixed['real'])
        self.assertIn('schema 1', mixed['note'])
        self.assertEqual((mixed['unchecked_a'], mixed['unchecked_b']), (1, 0))

    def test_stats_use_valid_runs_and_show_the_first_run(self):
        runs = []
        for index, (endpoint, valid) in enumerate([(1458.0, True), (234.0, True), (230.0, True), (999.0, False)]):
            run = clean_run(debug_endpoint_ms=endpoint, app='A', order_index=index, valid=valid,
                            invalid_reasons=[] if valid else ['screen locked (before)'])
            runs.append(run)
        stats = bench.app_stats(runs, 'A', 'old', resamples=100)
        summary = stats['metrics']['debug_endpoint_ms']
        self.assertEqual(summary['n'], 3)
        self.assertEqual(summary['median'], 234.0)
        self.assertEqual(summary['first_run'], 1458.0)
        self.assertEqual(summary['median_without_first_run'], 232.0)
        self.assertEqual(stats['excluded'], [{'order_index': 3, 'reasons': ['screen locked (before)']}])


class PageSetTests(unittest.TestCase):
    def test_the_committed_pages_are_what_the_generator_writes(self):
        self.assertEqual(pages.differences(), [])

    def test_ten_static_pages_of_50_to_300_kib_with_an_image_css_and_a_script(self):
        for index in range(bench.PAGE_COUNT):
            folder = bench.PAGES_DIR / f'page{index}'
            total = sum((folder / name).stat().st_size for name in pages.FILES)
            with self.subTest(page=index):
                self.assertGreaterEqual(total, 50 * 1024)
                self.assertLessEqual(total, 300 * 1024)
                document = (folder / 'index.html').read_text()
                for reference in ('src="image.png"', 'href="style.css"', 'src="app.js"'):
                    self.assertIn(reference, document)
                self.assertTrue((folder / 'image.png').read_bytes().startswith(b'\x89PNG\r\n\x1a\n'))

    def test_the_script_does_nothing_that_blocks_a_proactive_discard(self):
        for index in range(bench.PAGE_COUNT):
            script = (bench.PAGES_DIR / f'page{index}' / 'app.js').read_text()
            for forbidden in ('document.title', 'setInterval', 'setTimeout', 'Notification', 'Audio', 'icon'):
                self.assertNotIn(forbidden, script)

    def test_every_site_is_its_own_registrable_domain(self):
        hosts = [bench.site_host(i) for i in range(bench.PAGE_COUNT)]
        self.assertEqual(hosts[0], 'bench0.test')
        self.assertEqual(len(set(hosts)), bench.PAGE_COUNT)
        for host in hosts:
            self.assertEqual(host.count('.'), 1)  # benchN.test, never siteN.bench.test
        self.assertEqual(bench.site_url(3, 8000), 'http://bench3.test:8000/')
        self.assertEqual(bench.page_for_host('bench3.test:8000'), 3)
        self.assertEqual(bench.page_for_host('bench13.test'), 3)
        self.assertIsNone(bench.page_for_host('site3.bench.test'))
        self.assertIsNone(bench.page_for_host('127.0.0.1:8000'))

    def test_the_host_resolver_rule_maps_bench_sites_and_nothing_else_resolves(self):
        self.assertEqual(bench.host_resolver_rules(), 'MAP bench*.test 127.0.0.1, MAP * ^NOTFOUND')
        self.assertEqual(bench.host_resolver_rules(allow_network=True), 'MAP bench*.test 127.0.0.1')
        options = argparse.Namespace(allow_network=False, flag=['--x'])
        flags = bench.browser_flags('/tmp/p', 9222, options)
        self.assertIn('--host-resolver-rules=MAP bench*.test 127.0.0.1, MAP * ^NOTFOUND', flags)
        self.assertIn('--window-size=1440,900', flags)
        self.assertEqual(flags[-1], '--x')

    def test_the_loopback_server_serves_bench_hosts_only(self):
        server = bench.PageServer(expected_hosts=['bench0.test', 'bench1.test'])
        try:
            def get(path, host):
                request = urllib.request.Request(f'http://127.0.0.1:{server.port}{path}', headers={'Host': host})
                with urllib.request.urlopen(request, timeout=5) as response:
                    return response.status, response.headers['Content-Type'], response.read()
            status, kind, body = get('/', 'bench2.test:80')
            self.assertEqual((status, kind), (200, 'text/html; charset=utf-8'))
            self.assertEqual(body, (bench.PAGES_DIR / 'page2' / 'index.html').read_bytes())
            self.assertEqual(get('/image.png', 'bench12.test')[2], (bench.PAGES_DIR / 'page2' / 'image.png').read_bytes())
            for path, host in (('/', 'example.com'), ('/../secret', 'bench1.test'), ('/other.html', 'bench1.test')):
                with self.assertRaises(urllib.error.HTTPError) as caught:
                    get(path, host)
                self.assertEqual(caught.exception.code, 404)
                caught.exception.close()
            self.assertEqual(server.served['bench2.test'], 1)
            self.assertEqual(server.served['bench1.test'], 0)
        finally:
            server.close()


TABS = [
    {'tabUrl': 'chrome://newtab/', 'title': 'New Tab', 'visibility': 0, 'state': 0, 'canDiscard': True,
     'cannotDiscardReasons': [], 'utilityRank': 3, 'id': 1, 'isAutoDiscardable': True},
    {'tabUrl': 'http://bench0.test:9/', 'title': 'Bench page 0', 'visibility': 0, 'state': 0, 'canDiscard': True,
     'cannotDiscardReasons': [], 'utilityRank': 1, 'id': 2},
    {'tabUrl': 'http://bench1.test:9/', 'title': 'Bench page 1', 'visibility': 0, 'state': 0, 'canDiscard': True,
     'cannotDiscardReasons': [], 'utilityRank': 2, 'id': 3},
    {'tabUrl': 'http://bench2.test:9/', 'title': 'Bench page 2', 'visibility': 2, 'state': 0, 'canDiscard': False,
     'cannotDiscardReasons': ['Visible', 'Active tab'], 'utilityRank': 5, 'id': 4},
    {'tabUrl': 'chrome://discards/', 'title': 'Discards', 'visibility': 1, 'state': 0, 'canDiscard': False,
     'cannotDiscardReasons': ['Active tab'], 'utilityRank': 4, 'id': 5},
]


class DiscardTests(unittest.TestCase):
    def test_reasons_are_chromiums_enum_values(self):
        self.assertEqual(bench.DISCARD_REASONS, {'external': 0, 'proactive': 2})
        script = bench.discards_script(['http://bench0.test:9/'], 'proactive')
        self.assertIn('const discard = ["http://bench0.test:9/"], reason = 2, wantDumps = true;', script)
        self.assertIn('reason = 0', bench.discards_script(['x'], 'external', dumps=False))
        self.assertIn('const discard = null', bench.discards_script())
        parser_reasons = bench.parse_args(['--app', 'x', '--profile-template', 'y']).reason
        self.assertEqual(parser_reasons, 'proactive')

    def test_tabs_parse_without_titles_or_foreign_paths(self):
        tabs = bench.parse_tabs(TABS + [{'tabUrl': 'https://example.com/private?q=1', 'state': 5, 'visibility': 0}])
        self.assertEqual([t['url'] for t in tabs], ['chrome://newtab', 'http://bench0.test:9/', 'http://bench1.test:9/',
                                                    'http://bench2.test:9/', 'chrome://discards', 'https:'])
        self.assertNotIn('example.com', json.dumps(tabs))
        self.assertNotIn('Bench page', json.dumps(tabs))
        self.assertEqual(tabs[3]['visibility'], 'visible')
        self.assertEqual(tabs[5]['state'], 'discarded')
        self.assertTrue(tabs[4]['discards_page'])

    def test_choose_the_least_important_bench_tabs(self):
        tabs = bench.parse_tabs(TABS)
        self.assertEqual(bench.choose_discards(tabs, 2), ['http://bench0.test:9/', 'http://bench1.test:9/'])
        self.assertEqual(bench.choose_discards(tabs, 1), ['http://bench0.test:9/'])  # rank 1 is the least important
        self.assertEqual(bench.choose_discards(tabs, 10), ['http://bench0.test:9/', 'http://bench1.test:9/',
                                                           'http://bench2.test:9/'])
        self.assertEqual(bench.choose_discards(tabs, 0), [])

    def test_recently_visible_is_never_given_as_the_cause_of_a_refusal(self):
        infos = [dict(t, cannotDiscardReasons=['Tab is recently visible']) if t['id'] in (2, 3) else t for t in TABS]
        infos = [dict(t, cannotDiscardReasons=['Tab is recently visible', 'Tab is playing audio'], state=0)
                 if t['id'] == 3 else t for t in infos]
        after = bench.parse_tabs([dict(t, state=5) if t['id'] == 2 else t for t in infos])
        summary = bench.summarize_discards(2, ['http://bench0.test:9/', 'http://bench1.test:9/'], after, 'proactive')
        # bench0 was discarded: its "recently visible" is not reported at all. bench1 was refused for audio.
        self.assertEqual(summary['refused_tabs'], [{'url': 'http://bench1.test:9/', 'state': 'active',
                                                    'reasons': ['Tab is playing audio'],
                                                    'reasons_left_out': ['Tab is recently visible']}])
        self.assertEqual(summary['refusal_reasons'], {'Tab is playing audio': 1})
        only = bench.parse_tabs([dict(t, cannotDiscardReasons=['Tab is recently visible']) for t in TABS])
        refused = bench.summarize_discards(1, ['http://bench0.test:9/'], only, 'proactive')['refused_tabs'][0]
        self.assertEqual(refused['reasons'], ['no reason given'])
        self.assertIn('ignores recent visibility', summary['reasons_note'])
        self.assertIn("product's own automatic unload would be refused", summary['reasons_note'])

    def test_a_refused_proactive_discard_is_reported_with_its_reasons(self):
        after = bench.parse_tabs([dict(t, state=5) if t['id'] in (2, 3) else t for t in TABS])
        requested = ['http://bench0.test:9/', 'http://bench1.test:9/', 'http://bench2.test:9/']
        summary = bench.summarize_discards(3, requested, after, 'proactive')
        self.assertEqual((summary['requested'], summary['discarded'], summary['refused']), (3, 2, 1))
        self.assertEqual(summary['refused_tabs'], [{'url': 'http://bench2.test:9/', 'state': 'active',
                                                    'reasons': ['Visible', 'Active tab']}])
        self.assertEqual(summary['refusal_reasons'], {'Active tab': 1, 'Visible': 1})
        self.assertTrue(summary['fell_short'])

    def test_an_external_discard_and_one_that_falls_short(self):
        after = bench.parse_tabs([dict(t, state=5) if t['id'] in (2, 3, 4) else t for t in TABS])
        requested = ['http://bench0.test:9/', 'http://bench1.test:9/', 'http://bench2.test:9/']
        summary = bench.summarize_discards(3, requested, after, 'external')
        self.assertEqual((summary['discarded'], summary['refused'], summary['fell_short']), (3, 0, False))
        short = bench.summarize_discards(8, requested, after, 'external')
        self.assertTrue(short['fell_short'])
        self.assertEqual((short['wanted'], short['requested']), (8, 3))
        gone = bench.summarize_discards(1, ['http://bench9.test:9/'], after, 'proactive')
        self.assertEqual(gone['refused_tabs'], [{'url': 'http://bench9.test:9/', 'state': 'gone',
                                                 'reasons': ['no reason given']}])

    def test_debug_pages_are_turned_on_in_the_runs_copy_only(self):
        with tempfile.TemporaryDirectory() as temp:
            profile, outside = Path(temp) / 'copy', Path(temp) / 'template-local-state'
            profile.mkdir()
            bench.enable_debug_pages(profile)
            self.assertEqual(json.loads((profile / 'Local State').read_text()), {'internal_only_uis_enabled': True})
            (profile / 'Local State').write_text(json.dumps({'browser': {'x': 1}, 'internal_only_uis_enabled': False}))
            bench.enable_debug_pages(profile)
            self.assertEqual(json.loads((profile / 'Local State').read_text()),
                             {'browser': {'x': 1}, 'internal_only_uis_enabled': True})
            outside.write_text(json.dumps({'kept': True}))
            (profile / 'Local State').unlink()
            (profile / 'Local State').symlink_to(outside)
            bench.enable_debug_pages(profile)
            self.assertFalse((profile / 'Local State').is_symlink())
            self.assertEqual(json.loads(outside.read_text()), {'kept': True})
            self.assertEqual(json.loads((profile / 'Local State').read_text()),
                             {'kept': True, 'internal_only_uis_enabled': True})

    def test_page_hidden_means_no_loaded_tab_is_visible(self):
        self.assertFalse(bench.page_hidden(bench.parse_tabs(TABS)))
        occluded = [dict(t, visibility=1) for t in TABS]
        self.assertTrue(bench.page_hidden(bench.parse_tabs(occluded)))
        self.assertIsNone(bench.page_hidden([]))

    def test_chromium_memory_dumps_keep_no_description(self):
        dumps = {'success': True,
                 'processDumps': [
                     {'processType': 1, 'pid': {'pid': 100}, 'serviceName': None,
                      'osDump': {'privateFootprintKb': 150000, 'residentSetKb': 250000, 'sharedFootprintKb': 9000},
                      'chromeAllocatorDumps': {'malloc': {'numericEntries': {'effective_size': 52428800}},
                                               'partition_alloc': {'numericEntries': {'size': 1048576}},
                                               'v8': {'numericEntries': {}}}},
                     {'processType': 2, 'pid': {'pid': 104},
                      'osDump': {'privateFootprintKb': 30000, 'residentSetKb': 60000, 'sharedFootprintKb': 1000},
                      'chromeAllocatorDumps': {}}],
                 'processDescriptions': [{'pid': {'pid': 100}, 'description': 'Browser'},
                                         {'pid': {'pid': 104}, 'description': 'My Bank Statement, https://bank.example/acct?id=9'}]}
        parsed = bench.parse_memory_dumps(dumps)
        self.assertTrue(parsed['success'])
        self.assertEqual(parsed['private_footprint_mib'], round(180000 / 1024, 1))
        browser, renderer = parsed['processes']
        self.assertEqual((browser['index'], browser['type'], browser['role'], browser['private_footprint_kib']),
                         (0, 'browser', 'browser', 150000))
        self.assertEqual(browser['allocators_kib'], {'malloc': 51200, 'partition_alloc': 1024})
        self.assertEqual((renderer['type'], renderer['role'], renderer['bench_main_frames']),
                         ('renderer', 'renderer: other content', 0))
        text = json.dumps(parsed)
        for private in ('Bank', 'bank.example', 'acct', '104', 'description'):
            self.assertNotIn(private, text)
        self.assertIsNone(bench.parse_memory_dumps(None))

    def dumps(self, *descriptions):
        return {'success': True,
                'processDumps': [{'processType': 2, 'pid': {'pid': 200 + i}, 'osDump': {'privateFootprintKb': 1000}}
                                 for i in range(len(descriptions))],
                'processDescriptions': [{'pid': {'pid': 200 + i}, 'description': d} for i, d in enumerate(descriptions)]}

    def test_one_benchmark_page_per_renderer_from_chromiums_main_frames(self):
        tabs = bench.parse_tabs(TABS)
        hosts = bench.bench_title_hosts(TABS)
        self.assertEqual(hosts, {'Bench page 0': 'bench0.test', 'Bench page 1': 'bench1.test',
                                 'Bench page 2': 'bench2.test'})
        good_dumps = self.dumps('Bench page 0', 'Bench page 1', 'http://bench2.test:9/', 'New Tab', 'Renderer',
                                'Discards')
        good = bench.parse_memory_dumps(good_dumps, hosts)
        check = bench.renderer_sharing_check(bench.described_frames(good_dumps, hosts), tabs)
        self.assertEqual((check['method'], check['ok'], check['bench_main_frames'], check['live_bench_tabs']),
                         (bench.STRONG_CHECK, True, 3, 3))
        self.assertEqual([p['bench_hosts'] for p in good['processes'][:3]],
                         [['bench0.test'], ['bench1.test'], ['bench2.test']])
        self.assertEqual(good['processes'][4]['role'], 'renderer: no page (the spare)')
        # Two benchmark tabs in one renderer: the process count would still pass (one renderer fewer, one spare more).
        shared = self.dumps('Bench page 0, Bench page 1', 'http://bench2.test:9/', 'New Tab', 'Renderer', 'Renderer')
        check = bench.renderer_sharing_check(bench.described_frames(shared, hosts), tabs)
        self.assertEqual((check['ok'], check['shared_renderers']), (False, 1))
        missing = self.dumps('Bench page 0', 'New Tab')
        self.assertFalse(bench.renderer_sharing_check(bench.described_frames(missing, hosts), tabs)['ok'])
        inactive = bench.parse_memory_dumps(self.dumps('Bench page 0; Subframe: http://bench1.test:9 (in x)',
                                                       'BFCache: http://bench1.test:9', 'Bench page 2'), hosts)
        self.assertEqual([p['bench_main_frames'] for p in inactive['processes']], [1, 0, 1])

    def test_the_strong_check_replaces_the_weaker_one_when_dumps_exist(self):
        state = clean_state(renderer_check=bench.renderer_check([{'type': 'renderer'}] * 5, 3, 1))
        visit = {'tabs': TABS, 'dumps': self.dumps('Bench page 0', 'Bench page 1', 'Bench page 2', 'Renderer')}
        bench.apply_discards_visit(state, visit)
        self.assertEqual((state['renderer_check']['method'], state['renderer_check']['ok']), (bench.STRONG_CHECK, True))
        weak = clean_state(renderer_check=bench.renderer_check([{'type': 'renderer'}] * 5, 3, 1))
        bench.apply_discards_visit(weak, {'tabs': TABS, 'dumps': None})
        self.assertEqual(weak['renderer_check']['method'], bench.WEAK_CHECK)

    def test_partial_dumps_count_frames_from_the_complete_descriptions(self):
        dumps = self.dumps('Bench page 0', 'Bench page 1', 'Bench page 2', 'Renderer', 'Browser')
        dumps['processDumps'] = dumps['processDumps'][1:3]  # bench0's renderer has no dump, but is described
        state = clean_state(renderer_check=bench.renderer_check([{'type': 'renderer'}] * 4, 3))
        bench.apply_discards_visit(state, {'tabs': TABS, 'dumps': dumps})
        check = state['renderer_check']
        self.assertEqual((check['method'], check['ok'], check['bench_main_frames'], check['renderers']),
                         (bench.STRONG_CHECK, True, 3, 4))  # 'Browser' is not a renderer

    def test_incomplete_dumps_fall_back_to_the_weaker_check_and_never_fail_the_run(self):
        weak = bench.renderer_check([{'type': 'renderer'}] * 4, 3)
        unsure = self.dumps('Bench page 0')  # would fail the strong check: 1 frame for 3 live benchmark tabs
        unsure['success'] = False
        state = clean_state(renderer_check=dict(weak))
        bench.apply_discards_visit(state, {'tabs': TABS, 'dumps': unsure})
        self.assertEqual((state['renderer_check']['method'], state['renderer_check']['ok']), (bench.WEAK_CHECK, True))
        self.assertIn('success is false', state['renderer_check']['note'])
        undescribed = self.dumps('Bench page 0', 'Bench page 1')
        undescribed['processDescriptions'] = []
        state = clean_state(renderer_check=dict(weak))
        bench.apply_discards_visit(state, {'tabs': TABS, 'dumps': undescribed})
        self.assertEqual(state['renderer_check']['method'], bench.WEAK_CHECK)
        self.assertIn('no renderer has a description', state['renderer_check']['note'])
        self.assertEqual(bench.invalid_reasons(clean_run(memory_with_tabs=state)), [])

    def test_a_discards_visit_lands_on_the_state(self):
        state = clean_state()
        bench.apply_discards_visit(state, {'tabs': TABS, 'dumps': None, 'visibility_state': 'hidden',
                                           'device_pixel_ratio': 2, 'errors': ['getProcessMemoryDumps is not in this build']})
        self.assertFalse(state['page_hidden'])
        self.assertIsNone(state['chromium'])
        self.assertEqual(state['tab_states'], {'active': 4})
        self.assertEqual(state['discards_page']['errors'], ['getProcessMemoryDumps is not in this build'])


class FakeSocket:
    """A browser target's end of the WebSocket: answers the upgrade, then scripted replies by method."""

    def __init__(self, replies, accept_ok=True):
        self.replies, self.accept_ok = replies, accept_ok
        self.inbox, self.sent, self.upgraded = b'', [], False

    def sendall(self, data):
        if not self.upgraded:
            key = data.split(b'Sec-WebSocket-Key: ')[1].split(b'\r\n')[0]
            accept = base64.b64encode(hashlib.sha1(key + bench.WS_GUID.encode()).digest()) if self.accept_ok else b'x'
            self.inbox += b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: ' + accept + \
                b'\r\n\r\n'
            self.upgraded = True
            return
        reader = io.BytesIO(data)
        fin, opcode, payload = bench.ws_read_frame(reader.read)
        if opcode != 1:
            return
        message = json.loads(payload)
        self.sent.append(message)
        replies = self.replies.get(message['method'], [])
        for reply in (replies(message) if callable(replies) else replies):
            reply = dict(reply)
            if reply.get('id') == 'same':
                reply['id'] = message['id']
            body = json.dumps(reply).encode()
            if len(body) > 40:  # split into a fragment and a continuation, as browsers may
                self.inbox += bytes([0x01, len(body[:20])]) + body[:20]
                rest = body[20:]
                self.inbox += bench.ws_frame(rest, 0x0)
            else:
                self.inbox += bench.ws_frame(body, 0x1)

    def recv(self, size):
        data, self.inbox = self.inbox[:size], self.inbox[size:]
        return data

    def settimeout(self, timeout):
        pass

    def close(self):
        pass


class WebSocketTests(unittest.TestCase):
    def test_frames_round_trip_at_every_length_size(self):
        for size in (0, 5, 125, 126, 300, 65535, 70000):
            payload = bytes(range(256)) * (size // 256) + bytes(range(size % 256))
            for mask in (None, b'\x01\x02\x03\x04'):
                frame = bench.ws_frame(payload, 0x1, mask)
                with self.subTest(size=size, masked=mask is not None):
                    self.assertEqual(bench.ws_read_frame(io.BytesIO(frame).read), (True, 0x1, payload))
                    if mask:
                        self.assertNotEqual(frame[-size:] if size else b'', payload if size else b'x')

    def test_calls_skip_events_reassemble_fragments_and_raise_errors(self):
        histograms = {'histograms': HISTOGRAMS}
        replies = {'Browser.getHistograms': [{'method': 'Target.targetCreated', 'params': {}},
                                             {'id': 'same', 'result': histograms}],
                   'Target.closeTarget': [{'id': 'same', 'error': {'code': -32000, 'message': 'No target'}}]}
        socket = FakeSocket(replies)
        session = bench.DevToolsSession('ws://127.0.0.1:9/devtools/browser/x', connect=lambda address, timeout: socket)
        self.assertEqual(session.call('Browser.getHistograms', {'query': 'Startup.'}), histograms)
        self.assertEqual(socket.sent[0], {'id': 1, 'method': 'Browser.getHistograms', 'params': {'query': 'Startup.'}})
        with self.assertRaises(bench.DevToolsError):
            session.call('Target.closeTarget', {'targetId': 't'})

    def test_the_discards_window_is_navigated_when_it_stays_blank_and_must_be_another_window(self):
        state = {'navigated': False}

        def evaluate(message):
            href = 'chrome://discards/ complete' if state['navigated'] else 'about:blank complete'
            return [{'id': 'same', 'result': {'result': {'type': 'string', 'value': href}}}]

        def navigate(message):
            state['navigated'] = True
            return [{'id': 'same', 'result': {'frameId': 'f'}}]

        def window(message):
            return [{'id': 'same', 'result': {'windowId': 2 if message['params']['targetId'] == 'discards' else 1,
                                              'bounds': {}}}]
        replies = {'Target.createTarget': [{'id': 'same', 'result': {'targetId': 'discards'}}],
                   'Target.attachToTarget': [{'method': 'Target.attachedToTarget', 'params': {}},
                                             {'id': 'same', 'result': {'sessionId': 'S'}}],
                   'Runtime.evaluate': evaluate, 'Page.navigate': navigate, 'Browser.getWindowForTarget': window}
        socket = FakeSocket(replies)
        session = bench.DevToolsSession('ws://127.0.0.1:9/devtools/browser/x', connect=lambda address, timeout: socket)
        target, page, how, separate = bench.open_discards_window(session, main_target='tab', wait=0.3)
        self.assertEqual((target, page, how, separate), ('discards', 'S', 'background window, navigated', True))
        created = [m for m in socket.sent if m['method'] == 'Target.createTarget']
        self.assertEqual(created[0]['params'], {'url': 'chrome://discards', 'newWindow': True, 'background': True})
        self.assertTrue(all(m.get('sessionId') == 'S' for m in socket.sent if m['method'] in ('Runtime.evaluate',
                                                                                              'Page.navigate')))

    def test_a_discards_window_that_never_loads_is_closed_and_reported(self):
        replies = {'Target.createTarget': [{'id': 'same', 'result': {'targetId': 'discards'}}],
                   'Target.attachToTarget': [{'id': 'same', 'result': {'sessionId': 'S'}}],
                   'Runtime.evaluate': [{'id': 'same', 'result': {'result': {'value': 'about:blank complete'}}}],
                   'Page.navigate': [{'id': 'same', 'result': {}}], 'Target.closeTarget': [{'id': 'same', 'result': {}}]}
        socket = FakeSocket(replies)
        session = bench.DevToolsSession('ws://127.0.0.1:9/devtools/browser/x', connect=lambda address, timeout: socket)
        with self.assertRaises(bench.DevToolsError) as caught:
            bench.open_discards_window(session, wait=0.2)
        self.assertIn('background window, navigated: stayed at about:blank', str(caught.exception))
        self.assertIn('window in front, navigated', str(caught.exception))
        self.assertEqual(sum(1 for m in socket.sent if m['method'] == 'Target.closeTarget'), 2)

    def test_a_wrong_accept_key_is_refused(self):
        with self.assertRaises(bench.DevToolsError):
            bench.DevToolsSession('ws://127.0.0.1:9/x', connect=lambda address, timeout: FakeSocket({}, accept_ok=False))


class BundleTests(unittest.TestCase):
    def make_app(self, temp, info, files=('Zeta', 'Crescent Browser')):
        app = Path(temp) / 'X.app'
        (app / 'Contents/MacOS').mkdir(parents=True)
        for name in files:
            (app / 'Contents/MacOS' / name).write_bytes(b'#!')
        (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(info))
        return app

    def test_the_executable_comes_from_cfbundleexecutable_not_the_first_file(self):
        with tempfile.TemporaryDirectory() as temp:
            app = self.make_app(temp, {'CFBundleExecutable': 'Crescent Browser', 'CFBundleIdentifier': 'com.example.x'},
                                files=('Alpha', 'Crescent Browser'))
            self.assertEqual(bench.bundle_executable(app).name, 'Crescent Browser')
            (app / 'Contents/Info.plist').write_bytes(plistlib.dumps({'CFBundleExecutable': 'Missing'}))
            with self.assertRaises(ValueError):
                bench.bundle_executable(app)
            (app / 'Contents/Info.plist').write_bytes(plistlib.dumps({}))
            with self.assertRaises(ValueError):
                bench.bundle_executable(app)

    def test_arc_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            app = self.make_app(temp, {'CFBundleExecutable': 'Arc', 'CFBundleIdentifier': 'company.thebrowser.Browser'},
                                files=('Arc',))
            with self.assertRaises(SystemExit):
                bench.describe_app(app, 'arc')

    def test_bundle_size_counts_files_and_skips_links(self):
        with tempfile.TemporaryDirectory() as temp:
            app = Path(temp) / 'X.app'
            (app / 'Contents/MacOS').mkdir(parents=True)
            (app / 'Contents/MacOS/X').write_bytes(b'a' * 1048576)
            (app / 'Contents/MacOS/X').chmod(0o755)
            (app / 'Contents/Info.plist').write_bytes(b'b' * 1024)
            (app / 'link').symlink_to(app / 'Contents/MacOS/X')
            size = bench.bundle_size(app)
            self.assertEqual(size['files'], 2)
            self.assertEqual(size['executables_and_libraries'], 1)
            self.assertAlmostEqual(size['mib'], 1.0, delta=0.01)

    def test_build_kind_reads_the_out_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / 'out'
            (out / 'X.app').mkdir(parents=True)
            (out / 'args.gn').write_text('is_component_build = true\nis_official_build=false\n')
            kind = bench.build_kind(out / 'X.app')
            self.assertTrue(kind['component_build'])
            self.assertFalse(kind['official_build'])
            (out / 'args.gn').write_text('is_component_build=false\nis_official_build=true\n')
            kind = bench.build_kind(out / 'X.app')
            self.assertFalse(kind['component_build'])
            self.assertTrue(kind['official_build'])

    def test_not_measured_names_the_budgets_a_person_or_arc_is_needed_for(self):
        text = ' '.join(bench.NOT_MEASURED)
        for word in ('Space switch', 'Command bar', 'Energy', 'Arc', 'sidebar painted'):
            self.assertIn(word, text)


def options(**changes):
    values = dict(seed=0, bootstrap=100, launch='exec', settle=8.0, samples=1, sample_interval=10.0, tabs=3, discard=2,
                  reason='proactive', allow_network=False, flag=[], reference_scale=None, label='', compare_label='',
                  discards_page=True, dedup=True)
    values.update(changes)
    return argparse.Namespace(**values)


def full_state():
    host = FakeHost(rusage={100: usage(200000, start=1), 101: usage(90000, start=2), 102: usage(15000, start=3),
                            103: usage(8000, start=4), 104: usage(25000, start=5), 105: usage(26000, start=6),
                            106: usage(1000, start=7)})
    state = bench.summarize_state([bench.read_processes(host, 100, {})], {'live_tabs': 1, 'other_contents': [],
                                                                          'target_types': {'page': 1}})
    state['machine_memory'] = {'before': {'pressure': 'normal', 'swap_used_mib': 1.0},
                               'after': {'pressure': 'normal', 'swap_used_mib': 1.0}}
    return state


def synthetic_runs(apps=('A', 'B'), runs_per_app=3):
    runs = []
    for index, key in enumerate(bench.alternate(list(apps), runs_per_app)):
        run = clean_run(app=key, label=key, order_index=index, app_run_index=index // len(apps),
                        first_of_app=index < len(apps), debug_endpoint_ms=230.0 + index + (40 if key == 'B' else 0),
                        first_page_target_ms=240.0, startup_histograms=dict(read_at_ms=10000.0,
                                                                            **bench.parse_histograms(HISTOGRAMS)),
                        memory_first_window=full_state(), memory_with_tabs=dict(full_state(), tabs=3),
                        tab_open_ms_median=10.0)
        run['valid'] = not bench.invalid_reasons(run)
        runs.append(run)
    return runs


class ReportTests(unittest.TestCase):
    def apps(self):
        return {key: {'label': key, 'name': 'x/Crescent Browser.app', 'bundle_id': 'com.example.dev', 'version': '1',
                      'executable': 'Contents/MacOS/Crescent Browser', 'build': {}, 'size': {}} for key in ('A', 'B')}

    def test_a_report_matches_the_documented_schema(self):
        opts = options()
        report = bench.build_report(bench.method_block(opts, 3, True), {'arch': 'arm64'}, self.apps(), synthetic_runs(),
                                    opts)
        self.assertEqual(bench.validate_report(report), [])
        self.assertEqual(json.loads(json.dumps(report))['schema_version'], 2)
        self.assertEqual(report['median']['debug_endpoint_ms'], 232.0)
        self.assertNotIn('devtools_ms', json.dumps(report))
        verdict = report['comparison']['debug_endpoint_ms']
        self.assertEqual((verdict['median_a'], verdict['median_b'], verdict['real']), (232.0, 273.0, True))
        self.assertTrue(report['method']['runs_below_plan'])
        self.assertIn('debug_endpoint_ms', bench.format_table(report))

    def test_the_schema_check_finds_problems(self):
        opts = options()
        report = bench.build_report(bench.method_block(opts, 3, False), {}, {'A': self.apps()['A']},
                                    synthetic_runs(('A',)), opts)
        report['runs'][0]['valid'] = 'yes'
        del report['runs'][1]['memory_with_tabs']['footprint_mib']
        report['comparison'] = []
        errors = bench.validate_report(report)
        self.assertIn('runs[0].valid: str is not <class \'bool\'>', errors)
        self.assertIn('runs[1].memory_with_tabs.footprint_mib: missing', errors)
        self.assertTrue(any(e.startswith('report.comparison') for e in errors))

    def test_no_absolute_paths_or_names_reach_the_report(self):
        opts = options()
        report = bench.build_report(bench.method_block(opts, 3, False), {}, {'A': self.apps()['A']},
                                    synthetic_runs(('A',)), opts)
        text = json.dumps(report)
        self.assertNotIn('/Users/', text)
        self.assertNotIn('someone', text)

    def test_offline_compare_of_two_saved_reports_including_the_old_schema(self):
        old = {'machine': {'arch': 'arm64'}, 'build': {'official_build': True}, 'size': {'mib': 351.5},
               'runs': [{'devtools_ms': v, 'first_page_target_ms': v + 10,
                         'memory_first_window': {'processes': 7, 'rss_mib': 687.6},
                         'memory_with_tabs': {'processes': 16, 'rss_mib': 1513.3, 'tabs': 10}}
                        for v in (1458.0, 234.0, 230.0)]}
        opts = options()
        new = bench.build_report(bench.method_block(opts, 3, False), {}, {'A': self.apps()['A']},
                                 synthetic_runs(('A',)), opts)
        with tempfile.TemporaryDirectory() as temp:
            a, b, out = Path(temp) / 'old.json', Path(temp) / 'new.json', Path(temp) / 'ab.json'
            a.write_text(json.dumps(old))
            b.write_text(json.dumps(new))
            with contextlib.redirect_stdout(io.StringIO()) as printed:
                bench.main(['--compare', str(a), str(b), '--out', str(out), '--bootstrap', '50'])
            report = json.loads(out.read_text())
        self.assertIn('B against A', printed.getvalue())
        self.assertEqual(report['stats']['A']['metrics']['debug_endpoint_ms']['median'], 234.0)
        self.assertEqual(report['stats']['A']['metrics']['debug_endpoint_ms']['first_run'], 1458.0)
        verdict = report['comparison']['debug_endpoint_ms']
        self.assertEqual(verdict['median_b'], 231.0)
        # A is only schema 1 runs: never checked for a locked screen, so no verdict rests on them.
        self.assertEqual((verdict['real'], verdict['unchecked_a'], verdict['unchecked_b']), (None, 3, 0))
        self.assertTrue(verdict['verdict'].startswith('not judged'))
        self.assertIn('never checked for screen lock', printed.getvalue())
        self.assertIn('not judged', printed.getvalue())
        self.assertEqual(report['stats']['A']['unchecked_runs'], 3)
        self.assertEqual(report['method']['sources'], ['old.json', 'new.json'])
        self.assertFalse(report['runs'][0]['conditions_checked'])
        self.assertIn('probably taken with the screen locked', report['runs'][0]['unverified'][0])
        self.assertEqual(bench.validate_report(report), [])

    def test_failure_text_from_an_older_report_is_left_out(self):
        old = {'runs': [{'valid': False, 'error': f'OSError: {SECRET_PATH}', 'invalid_reasons': [
            'screen locked (before)', f'run failed: OSError: {SECRET_PATH}'], 'debug_endpoint_ms': 1.0}]}
        upgraded = bench.upgrade_run(old['runs'][0], 0)
        self.assertNotIn(SECRET_PATH, json.dumps(upgraded))
        self.assertEqual(upgraded['invalid_reasons'][0], 'screen locked (before)')


PRIVATE_TITLE, PRIVATE_URL = 'Private Inbox Title', 'https://private.example/inbox?id=7'
TRANSLOCATED = ('/private/var/folders/xy/T/AppTranslocation/0A1B/d/Crescent Browser.app/Contents/MacOS/'
                'Crescent Browser')


class FakeProcess:
    pid = 100

    def __init__(self, browser):
        self.browser = browser

    def terminate(self):
        self.browser.signals.append('terminate')
        self.browser.quit()

    def wait(self, timeout=None):
        return 0

    def kill(self):
        self.browser.signals.append('kill')
        self.browser.quit()


class FakeBrowser:
    """What run_once talks to: the launch, the DevTools HTTP endpoint, a DevTools session and the browser's processes.
    It has a tab the template brought (a private title and URL), refuses to discard bench1 (it plays audio), and lists
    "Tab is recently visible" for every hidden tab, as Chromium does."""

    def __init__(self, translocated=False, findable=True, closes=True, refuse=('bench1.test',)):
        self.translocated, self.findable, self.closes, self.refuse = translocated, findable, closes, set(refuse)
        self.up, self.launches, self.signals, self.seen_profiles = False, 0, [], []

    def observe(self, flags):
        self.launches += 1
        self.flags = list(flags)
        self.targets = [{'id': 'start', 'type': 'page', 'url': 'chrome://newtab/'},
                        {'id': 'template', 'type': 'page', 'url': PRIVATE_URL},
                        {'id': 'ui', 'type': 'browser_ui', 'url': 'chrome://omnibox-popup.top-chrome/'}]
        self.discarded = set()
        profile = Path(next(f.split('=', 1)[1] for f in flags if f.startswith('--user-data-dir=')))
        self.profile = profile
        self.seen_profiles.append({'entries': sorted(str(p.relative_to(profile)) for p in profile.rglob('*')),
                                   'local_state': json.loads((profile / 'Local State').read_text())})
        self.up = True

    def launch_exec(self, executable, flags):
        self.observe(flags)
        return FakeProcess(self)

    def launch_open(self, app, flags):
        self.observe(flags)

    def quit(self):
        self.up = False

    def kill(self, pid, sig):
        self.signals.append((pid, sig))
        if pid == 100 and sig == bench.signal.SIGTERM:
            self.quit()

    def cdp_json(self, port, path):
        if not self.up:
            raise ConnectionRefusedError('nothing listens')
        if path == '/json/version':
            return {'webSocketDebuggerUrl': 'ws://127.0.0.1:1/devtools/browser/fake'}
        if path == '/json/list':
            return [dict(t) for t in self.targets]
        raise ValueError(path)

    def cdp_open(self, port, url):
        parts = urllib.parse.urlsplit(url)
        request = urllib.request.Request(f'http://127.0.0.1:{parts.port}/', headers={'Host': parts.netloc})
        with urllib.request.urlopen(request, timeout=5) as response:
            response.read()  # the real loopback page server counts it
        self.targets.append({'id': parts.hostname, 'type': 'page', 'url': url})
        return {}

    def bench_targets(self):
        return [t for t in self.targets if bench.is_bench_url(t['url'])]

    def infos(self):
        tabs = self.bench_targets()
        infos = []
        for index, target in enumerate(tabs):
            active = index == len(tabs) - 1
            reasons = ['Tab is currently visible', 'Tab is currently active'] if active else ['Tab is recently visible']
            if urllib.parse.urlsplit(target['url']).hostname in self.refuse:
                reasons = reasons + ['Tab is playing audio']
            infos.append({'tabUrl': target['url'], 'title': f'Bench page {index}', 'visibility': 2 if active else 0,
                          'state': 5 if target['url'] in self.discarded else 0, 'canDiscard': False,
                          'cannotDiscardReasons': reasons, 'utilityRank': 50 if active else index + 1, 'id': index + 1})
        infos += [{'tabUrl': 'chrome://newtab/', 'title': 'New Tab', 'visibility': 0, 'state': 0, 'utilityRank': 40,
                   'id': 90, 'cannotDiscardReasons': ['Tab is recently visible']},
                  {'tabUrl': PRIVATE_URL, 'title': PRIVATE_TITLE, 'visibility': 0, 'state': 0, 'utilityRank': 41,
                   'id': 91, 'cannotDiscardReasons': []},
                  {'tabUrl': 'chrome://discards/', 'title': 'Discards', 'visibility': 1, 'state': 0, 'utilityRank': 60,
                   'id': 92, 'cannotDiscardReasons': ['Tab is currently active']}]
        return infos

    def dumps(self):
        tabs = self.bench_targets()
        descriptions = (['Browser', 'GPU Process', 'Utility (network.mojom.NetworkService)']
                        + [f'Bench page {tabs.index(t)}' for t in tabs if t['url'] not in self.discarded]
                        + ['New Tab', f'{PRIVATE_TITLE}, {PRIVATE_URL}', 'Omnibox Popup', 'Renderer', 'Discards'])
        kinds = [1, 3, 4] + [2] * (len(descriptions) - 3)
        return {'success': True,
                'processDumps': [{'processType': kind, 'pid': {'pid': 500 + i},
                                  'serviceName': 'network.mojom.NetworkService' if kind == 4 else None,
                                  'osDump': {'privateFootprintKb': 1000 * (i + 1), 'residentSetKb': 2000,
                                             'sharedFootprintKb': 100},
                                  'chromeAllocatorDumps': {'malloc': {'numericEntries': {'effective_size': 1048576}}}}
                                 for i, kind in enumerate(kinds)],
                'processDescriptions': [{'pid': {'pid': 500 + i}, 'description': d} for i, d in enumerate(descriptions)]}

    def session(self, url, timeout=30.0):
        return FakeSession(self)


class FakeSession:
    def __init__(self, browser):
        self.browser = browser
        self.sock = io.BytesIO()

    def call(self, method, params=None, session_id=None, timeout=30.0):
        if method == 'Browser.getHistograms':
            return {'histograms': HISTOGRAMS}
        if method == 'Target.createTarget':
            return {'targetId': 'discards'}
        if method == 'Target.attachToTarget':
            return {'sessionId': 'S'}
        if method == 'Browser.getWindowForTarget':
            return {'windowId': 2 if params['targetId'] == 'discards' else 1, 'bounds': {}}
        if method in ('Target.closeTarget', 'Page.navigate'):
            return {}
        if method == 'Browser.close':
            if self.browser.closes:
                self.browser.quit()
            raise bench.DevToolsError('the browser closed the DevTools connection')
        raise AssertionError(method)

    def evaluate(self, expression, session_id, timeout=30.0):
        if expression == bench.DISCARDS_READY:
            return 'chrome://discards/ complete'
        match = re.search(r'const discard = (null|\[.*?\]), reason = (\d+), wantDumps = (true|false);', expression)
        urls = json.loads(match.group(1))
        out = {'errors': [], 'visibility_state': 'hidden', 'device_pixel_ratio': 2, 'tabs': self.browser.infos()}
        if urls:
            for url in urls:
                if urllib.parse.urlsplit(url).hostname not in self.browser.refuse:
                    self.browser.discarded.add(url)
            out['tabs_after'] = self.browser.infos()
        if match.group(3) == 'true':
            out['dumps'] = self.browser.dumps()
        return json.dumps(out)

    def close(self):
        pass


class FakeRunHost(FakeHost):
    """The machine while a FakeBrowser runs: its process tree follows the browser's live tabs."""

    def __init__(self, browser):
        super().__init__()
        self.browser = browser

    def ps(self):
        b = self.browser
        lines = ['  1     0  1000 /sbin/launchd']
        if b.up and b.findable:
            argv0 = TRANSLOCATED if b.translocated else EXE
            lines.append(f"100     1 200000 {argv0} {' '.join(b.flags)}")
            lines.append(f'101   100 100000 {HELPER} (GPU) --type=gpu-process')
            lines.append(f'102   100  20000 {HELPER} --type=utility --utility-sub-type=network.mojom.NetworkService')
            lines.append('103   100   8000 /Apps/chrome_crashpad_handler --monitor-self')
            live = [t for t in b.targets if t['type'] == 'page' and t['url'] not in b.discarded]
            for index in range(len(live) + 2):  # + the browser UI page + the spare
                lines.append(f'{110 + index}   100  30000 {HELPER} (Renderer) --type=renderer')
        return '\n'.join(lines)

    def rusage(self, pid):
        if not self.browser.up:
            return {'error': 'ESRCH'}
        if pid == 103:
            return {'error': 'EPERM'}
        return usage(20000 + pid, start=1000 + pid)


def make_template(root):
    """A template copied from a live user-data folder: Singleton* links to the live browser, saved sessions."""
    template, live = Path(root) / 'template', Path(root) / 'live-browser'
    (template / 'Default' / 'Sessions').mkdir(parents=True)
    (template / 'Default' / 'Sessions' / 'Session_1').write_text(PRIVATE_URL)
    (template / 'Default' / 'Preferences').write_text('{}')
    (template / 'Local State').write_text(json.dumps({'browser': {'last': 1}}))
    live.mkdir()
    (live / 'socket').write_text('live')
    for name in ('SingletonLock', 'SingletonSocket', 'SingletonCookie'):
        (template / name).symlink_to(live / 'socket')
    return template, live


def make_app(root):
    app = Path(root) / 'Crescent Browser.app'
    (app / 'Contents' / 'MacOS').mkdir(parents=True)
    (app / 'Contents' / 'MacOS' / 'Crescent Browser').write_bytes(b'#!')
    (app / 'Contents' / 'Info.plist').write_bytes(plistlib.dumps({
        'CFBundleExecutable': 'Crescent Browser', 'CFBundleIdentifier': 'com.example.bench',
        'CFBundleShortVersionString': '1.0'}))
    return app


def running(browser):
    return patched(launch_exec=browser.launch_exec, launch_open=browser.launch_open, cdp_json=browser.cdp_json,
                   cdp_open=browser.cdp_open, DevToolsSession=browser.session, os_kill=browser.kill,
                   HISTOGRAM_WAIT_S=0, STOP_TIMEOUT_S=0.5, HELPER_WAIT_S=0.1, FIND_TIMEOUT_S=0.3)


def scratch_folders():
    return {p.name for p in Path(tempfile.gettempdir()).glob('crescent-bench-*')}


def run_options(**changes):
    return options(**dict(dict(settle=0, samples=1, sample_interval=0, tabs=3, discard=1), **changes))


class RunTests(unittest.TestCase):
    def run_once(self, browser, template, **changes):
        before = scratch_folders()
        with running(browser), contextlib.redirect_stderr(io.StringIO()) as stderr:
            run = bench.run_once(Path('/Apps/Crescent Browser.app'), Path(EXE), template, run_options(**changes),
                                 FakeRunHost(browser))
        self.stderr = stderr.getvalue()
        return run, scratch_folders() - before

    def test_a_run_copies_the_template_safely_and_measures_every_state(self):
        with tempfile.TemporaryDirectory() as temp:
            template, live = make_template(temp)
            browser = FakeBrowser()
            run, left = self.run_once(browser, template)
            seen = browser.seen_profiles[0]
            # The copy: no Singleton* link, no saved sessions, debug pages on, the template's Local State kept.
            self.assertEqual(seen['entries'], ['Default', 'Default/Preferences', 'Local State'])
            self.assertEqual(seen['local_state'], {'browser': {'last': 1}, 'internal_only_uis_enabled': True})
            # The template and the live browser it came from are untouched.
            self.assertTrue((template / 'Default' / 'Sessions' / 'Session_1').is_file())
            self.assertEqual(json.loads((template / 'Local State').read_text()), {'browser': {'last': 1}})
            self.assertTrue((template / 'SingletonLock').is_symlink())
            self.assertEqual((live / 'socket').read_text(), 'live')
        self.assertIsNone(run['error'])
        self.assertEqual(bench.invalid_reasons(run), [])
        self.assertEqual(left, set())
        self.assertEqual(run['pages_served'], {'bench0.test': 1, 'bench1.test': 1, 'bench2.test': 1})
        self.assertEqual(run['memory_first_window']['renderer_check']['method'], bench.WEAK_CHECK)
        for state in ('memory_with_tabs', 'memory_after_discard'):
            self.assertEqual(run[state]['renderer_check']['method'], bench.STRONG_CHECK)
            self.assertTrue(run[state]['renderer_check']['ok'])
        self.assertEqual(run['memory_after_discard']['renderer_check']['live_bench_tabs'], 2)
        self.assertEqual((run['discard']['requested'], run['discard']['discarded']), (1, 1))
        self.assertEqual(run['discard']['refused_tabs'], [])
        self.assertEqual(run['memory_with_tabs']['unreadable'], [{'pid': 103, 'type': 'other', 'error': 'EPERM'}])
        self.assertEqual(run['stop'], {'how': 'SIGTERM to the process this run started', 'leftover_helpers_stopped': 0,
                                       'browser_may_still_run': False})
        self.assertEqual(browser.signals, ['terminate'])
        text = json.dumps(run)
        for private in (PRIVATE_TITLE, 'private.example', 'inbox', 'Bench page', 'New Tab', 'Omnibox Popup'):
            self.assertNotIn(private, text)

    def test_a_refusal_lists_only_true_causes(self):
        with tempfile.TemporaryDirectory() as temp:
            run, _ = self.run_once(FakeBrowser(), make_template(temp)[0], discard=2)
        self.assertEqual((run['discard']['discarded'], run['discard']['refused']), (1, 1))
        self.assertEqual(run['discard']['refused_tabs'][0]['reasons'], ['Tab is playing audio'])
        self.assertEqual(run['discard']['refusal_reasons'], {'Tab is playing audio': 1})

    def test_a_template_with_a_link_is_refused_before_anything_launches(self):
        with tempfile.TemporaryDirectory() as temp:
            outside = Path(temp) / 'real-profile'
            (outside / 'Sessions').mkdir(parents=True)
            (outside / 'Sessions' / 'Session_1').write_text('keep')
            template = Path(temp) / 'template'
            template.mkdir()
            (template / 'Default').symlink_to(outside)
            browser = FakeBrowser()
            run, left = self.run_once(browser, template)
            self.assertIn('TemplateError', run['error'])
            self.assertEqual((browser.launches, left), (0, set()))
            self.assertEqual(run['stop']['how'], 'nothing was launched')
            app = make_app(temp)
            with running(browser), self.assertRaises(SystemExit) as caught:
                bench.main(['--app', str(app), '--profile-template', str(template), '--runs', '1'],
                           host=FakeRunHost(browser))
            self.assertIn('Default (a link)', str(caught.exception))
            self.assertEqual(browser.launches, 0)
            self.assertEqual((outside / 'Sessions' / 'Session_1').read_text(), 'keep')

    def test_template_checks_name_every_link_and_special_file(self):
        with tempfile.TemporaryDirectory() as temp:
            template, _ = make_template(temp)
            self.assertEqual(bench.template_problems(template), [])  # Singleton* links are left out, not refused
            (template / 'Default' / 'Cache').symlink_to(Path(temp) / 'elsewhere')
            self.assertEqual(bench.template_problems(template), ['Default/Cache (a link)'])
            if hasattr(os, 'mkfifo'):
                os.mkfifo(str(template / 'pipe'))
                self.assertIn('pipe (not a regular file)', bench.template_problems(template))

    def test_sessions_are_never_deleted_through_a_link(self):
        with tempfile.TemporaryDirectory() as temp:
            outside = Path(temp) / 'real'
            (outside / 'Sessions').mkdir(parents=True)
            profile = Path(temp) / 'copy'
            profile.mkdir()
            (profile / 'Profile 1').symlink_to(outside)
            with self.assertRaises(bench.TemplateError):
                bench.remove_sessions(profile)
            self.assertTrue((outside / 'Sessions').is_dir())
            (profile / 'Profile 1').unlink()
            (profile / 'Default' / 'Sessions').mkdir(parents=True)
            self.assertEqual(bench.remove_sessions(profile), ['Default/Sessions'])
            self.assertFalse((profile / 'Default' / 'Sessions').exists())

    def test_open_mode_finds_a_translocated_browser_and_stops_it_with_sigterm(self):
        with tempfile.TemporaryDirectory() as temp:
            browser = FakeBrowser(translocated=True)
            run, left = self.run_once(browser, make_template(temp)[0], launch='open')
        self.assertIsNone(run['error'])
        self.assertEqual(browser.signals, [(100, bench.signal.SIGTERM)])
        self.assertEqual(run['stop']['how'], 'SIGTERM to the browser found by its user-data folder')
        self.assertFalse(run['stop']['browser_may_still_run'])
        self.assertEqual((bench.invalid_reasons(run), left), ([], set()))

    def test_open_mode_closes_a_browser_it_never_found_over_devtools(self):
        with tempfile.TemporaryDirectory() as temp:
            browser = FakeBrowser(findable=False)
            run, left = self.run_once(browser, make_template(temp)[0], launch='open')
        self.assertIn('not found by its own user-data folder', run['error'])
        self.assertEqual(run['stop']['how'], 'Browser.close over the debugging endpoint (the pid was never found)')
        self.assertFalse(run['stop']['browser_may_still_run'])
        self.assertFalse(browser.up)
        self.assertEqual((browser.signals, left), ([], set()))

    def test_open_mode_reports_a_browser_it_cannot_stop(self):
        with tempfile.TemporaryDirectory() as temp:
            browser = FakeBrowser(findable=False, closes=False)
            run, left = self.run_once(browser, make_template(temp)[0], launch='open')
        self.assertTrue(run['stop']['browser_may_still_run'])
        self.assertIn('still answers', run['stop']['note'])
        self.assertIn('a browser this run started may still be running', bench.invalid_reasons(run))
        self.assertIn('WARNING: a browser this run started may still be running', self.stderr)
        self.assertEqual(len(left), 1)  # its folder is kept, and named on stderr only
        kept = Path(tempfile.gettempdir()) / left.pop()
        self.assertIn(str(kept), self.stderr)
        self.assertNotIn(str(kept), json.dumps(run))
        shutil.rmtree(kept)

    def test_an_open_that_fails_after_starting_the_app_still_stops_it(self):
        browser = FakeBrowser()

        def open_then_fail(app, flags):
            browser.observe(flags)  # the app started...
            raise subprocess.CalledProcessError(1, ['open', '-n', str(app)])  # ...and open still failed
        with tempfile.TemporaryDirectory() as temp, patched(launch_open=open_then_fail):
            before = scratch_folders()
            with running(browser), patched(launch_open=open_then_fail), contextlib.redirect_stderr(io.StringIO()):
                run = bench.run_once(Path('/Apps/Crescent Browser.app'), Path(EXE), make_template(temp)[0],
                                     run_options(launch='open'), FakeRunHost(browser))
            left = scratch_folders() - before
        self.assertTrue(run['error'].startswith('CalledProcessError while launching the browser'))
        self.assertEqual(browser.signals, [(100, bench.signal.SIGTERM)])
        self.assertEqual(run['stop']['how'], 'SIGTERM to the browser found by its user-data folder')
        self.assertFalse(run['stop']['browser_may_still_run'])
        self.assertEqual(left, set())

    def test_an_open_that_times_out_before_anything_shows_is_an_uncertain_stop(self):
        with tempfile.TemporaryDirectory() as temp:
            template, app, out = make_template(temp)[0], make_app(temp), Path(temp) / 'r.json'
            browser = FakeBrowser()

            def open_times_out(app, flags):  # e.g. a Gatekeeper prompt: the app may start after this run gives up
                raise subprocess.TimeoutExpired(['open', '-n', str(app)], 60)
            before = scratch_folders()
            with running(browser), patched(launch_open=open_times_out), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()) as stderr:
                status = bench.main(['--app', str(app), '--profile-template', str(template), '--runs', '1',
                                     '--tabs', '1', '--settle', '0', '--launch', 'open', '--out', str(out)],
                                    host=FakeRunHost(browser))
            kept = scratch_folders() - before
            report = json.loads(out.read_text())
        run = report['runs'][0]
        self.assertEqual(status, 3)
        self.assertTrue(run['stop']['browser_may_still_run'])
        self.assertFalse(run['valid'])
        self.assertIn('a browser this run started may still be running', run['invalid_reasons'])
        self.assertEqual(len(kept), 1)
        self.assertIn('folder was kept', stderr.getvalue())
        for name in kept:
            shutil.rmtree(Path(tempfile.gettempdir()) / name)

    def test_a_reused_root_pid_reads_and_kills_nothing(self):
        host = FakeHost(ps=f'''
  1     0  1000 /sbin/launchd
100     1  9000 /Applications/Someone Else.app/Contents/MacOS/Someone Else
150   100  9000 /Applications/Someone Else.app/Contents/MacOS/helper
''', rusage={100: usage(1, start=9), 150: usage(1, start=20)})
        seen = {100: 5}
        self.assertEqual(bench.read_processes(host, 100, seen), [])
        self.assertEqual(seen, {100: 5})
        signals = []
        with patched(os_kill=lambda pid, sig: signals.append((pid, sig)), STOP_TIMEOUT_S=0.2, HELPER_WAIT_S=0.1):
            bench.stop_browser(host, None, 100, seen)
        self.assertEqual(signals, [])

    def test_a_failing_copy_leaks_nothing(self):
        browser = FakeBrowser()

        def broken(template, profile):
            raise OSError('disk full')
        with tempfile.TemporaryDirectory() as temp, patched(copy_template=broken):
            run, left = self.run_once(browser, make_template(temp)[0])
        self.assertIn('OSError: disk full', self.stderr)
        self.assertEqual(run['error'], 'OSError while copying the profile template (the details are on stderr)')
        self.assertEqual((browser.launches, left), (0, set()))
        self.assertIsNotNone(run['conditions']['after'])


def all_strings(value):
    """Every string in a JSON value, keys included."""
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for key, item in value.items():
            yield key
            yield from all_strings(item)
    elif isinstance(value, list):
        for item in value:
            yield from all_strings(item)


SECRET_PATH, SECRET_HOST = '/Users/someone/private', 'private.example'


class FailureTextTests(unittest.TestCase):
    """Exception text carries paths and hosts: it must reach stderr only, never the report or stdout."""

    def run_main(self, launch='exec', **patches):
        with tempfile.TemporaryDirectory() as temp:
            template, app, out = make_template(temp)[0], make_app(temp), Path(temp) / 'r.json'
            browser = FakeBrowser()
            before = scratch_folders()
            with running(browser), patched(**patches), contextlib.redirect_stdout(io.StringIO()) as stdout, \
                    contextlib.redirect_stderr(io.StringIO()) as stderr:
                bench.main(['--app', str(app), '--profile-template', str(template), '--runs', '1', '--tabs', '2',
                            '--settle', '0', '--discard', '1', '--launch', launch,
                            f'--flag=--load-extension={SECRET_PATH}/ext', '--out', str(out)],
                           host=FakeRunHost(browser))
            report = json.loads(out.read_text())
            for name in scratch_folders() - before:
                shutil.rmtree(Path(tempfile.gettempdir()) / name)
        return report, stdout.getvalue(), stderr.getvalue(), temp

    def assertNothingLeaks(self, report, stdout, temp):
        for text in list(all_strings(report)) + [stdout]:
            for secret in (SECRET_PATH, 'someone', SECRET_HOST, temp, tempfile.gettempdir() + '/crescent-bench-'):
                self.assertNotIn(secret, text)

    def fail_with(self, error):
        def raiser(*args, **kwargs):
            raise error
        return raiser

    def test_no_failure_text_reaches_the_report_or_stdout(self):
        cases = {
            'launch': dict(launch_exec=self.fail_with(OSError(2, 'No such file', f'{SECRET_PATH}/Crescent Browser'))),
            'copy': dict(copy_template=self.fail_with(shutil.Error([(f'{SECRET_PATH}/x', f'/tmp/{SECRET_HOST}', 'no')]))),
            'tabs': dict(cdp_open=self.fail_with(urllib.error.URLError(f'http://{SECRET_HOST}:9/ {SECRET_PATH}'))),
            'sessions': dict(remove_sessions=self.fail_with(bench.TemplateError(
                f'Profile 1/https_{SECRET_HOST}_0.indexeddb goes through a link to {SECRET_PATH}'))),
        }
        for name, patches in cases.items():
            with self.subTest(failure=name):
                report, stdout, stderr, temp = self.run_main(**patches)
                run = report['runs'][0]
                self.assertFalse(run['valid'])
                self.assertIn('(the details are on stderr)', run['error'])
                self.assertIn(SECRET_PATH, stderr)  # the full text is not lost
                self.assertNothingLeaks(report, stdout, temp)
        self.assertEqual(report['method']['flags'][-1], '--load-extension')
        self.assertEqual(report['apps']['A']['name'], 'Crescent Browser.app')

    def test_an_open_failure_keeps_its_command_line_out_of_the_report(self):
        error = subprocess.CalledProcessError(1, ['open', '-n', f'{SECRET_PATH}/Crescent Browser.app'])
        report, stdout, stderr, temp = self.run_main(launch='open', launch_open=self.fail_with(error))
        self.assertTrue(report['runs'][0]['stop']['browser_may_still_run'])
        self.assertNothingLeaks(report, stdout, temp)

    def test_a_failure_to_stop_keeps_its_text_out_and_counts_as_maybe_running(self):
        error = OSError(1, 'Operation not permitted', f'{SECRET_PATH}/{SECRET_HOST}')
        report, stdout, stderr, temp = self.run_main(stop_browser=self.fail_with(error))
        run = report['runs'][0]
        self.assertEqual(run['error'], 'PermissionError while stopping the browser (the details are on stderr)')
        self.assertTrue(run['stop']['browser_may_still_run'])
        self.assertIn(SECRET_HOST, stderr)
        self.assertNothingLeaks(report, stdout, temp)

    def test_switches_are_recorded_by_name_and_the_app_by_its_bundle_name(self):
        method = bench.method_block(options(flag=[f'--load-extension={SECRET_PATH}', '--enable-features=X',
                                                  '--single']), 1, False)
        self.assertEqual(method['flags'][-3:], ['--load-extension', '--enable-features', '--single'])
        identity = bench.app_identity(Path(f'{SECRET_PATH}/Crescent Browser.app'), 'A', {})
        self.assertEqual(identity['name'], 'Crescent Browser.app')

    def test_condition_text_is_kept_only_in_known_forms(self):
        self.assertEqual(bench.parse_pmset_batt(f"Now drawing from '{SECRET_PATH}'"), 'other')
        raw = bench.parse_pmset_therm(PMSET_THERM_WARNING + f'opened {SECRET_PATH} for {SECRET_HOST}\n')['raw']
        self.assertEqual(raw[-1], 'a line of another form, left out')
        self.assertIn('Thermal warning level set to 2.', raw)
        self.assertEqual(bench.public_page_error(f'own remote: TypeError: {SECRET_HOST}'),
                         'an error whose text is left out')
        self.assertEqual(bench.public_page_error('own remote: TypeError'), 'own remote: TypeError')


def schema_bodies():
    text = bench.__doc__.split('\nJSON schema')[1].split('\nProcess types:')[0]
    bodies, current = {}, None
    for line in text.splitlines():
        start = re.match(r'^  ([a-z_]+): (.*)$', line)
        if start:
            current = start.group(1)
            bodies[current] = start.group(2)
        elif current and re.match(r'^    \S', line):
            bodies[current] += ' ' + line.strip()
    return bodies


def documented_schema():
    """The docstring's schema lines -> {object: set of keys}. Parenthesised notes are dropped before splitting."""
    text = bench.__doc__.split('\nJSON schema')[1].split('\nProcess types:')[0]
    bodies, current = {}, None
    for line in text.splitlines():
        start = re.match(r'^  ([a-z_]+): (.*)$', line)
        if start:
            current = start.group(1)
            bodies[current] = start.group(2)
        elif current and re.match(r'^    \S', line):
            bodies[current] += ' ' + line.strip()
    schema = {}
    for kind, body in bodies.items():
        while re.search(r'\([^()]*\)', body):
            body = re.sub(r'\([^()]*\)', '', body)
        keys = [item.strip() for item in body.split(',')]
        bad = [key for key in keys if not re.fullmatch(r'[a-z_0-9]+', key)]
        assert not bad, (kind, bad)
        schema[kind] = set(keys)
    return schema


def written_keys(report):
    """Every object in a report, by the docstring's object name -> the keys the tool wrote there."""
    found = collections.defaultdict(set)

    def add(kind, value):
        if isinstance(value, dict):
            found[kind].update(value)
    add('report', report)
    for kind in ('method', 'machine', 'median'):
        add(kind, report[kind])
    for app in report['apps'].values():
        add('app', app)
        add('build', app['build'])
        add('size', app['size'])
    for stats in report['stats'].values():
        add('app_stats', stats)
        for item in stats['excluded']:
            add('excluded', item)
        for summary in stats['metrics'].values():
            add('summary', summary)
    for verdict in (report['comparison'] or {}).values():
        add('verdict', verdict)
    for run in report['runs']:
        add('run', run)
        add('launch', run['launch'])
        add('stop', run['stop'])
        for conditions in run['conditions'].values():
            add('conditions', conditions)
            for kind in ('display', 'thermal', 'time_machine', 'spotlight'):
                add(kind, conditions[kind])
            add('memory_snapshot', conditions['memory'])
        add('startup_histograms', run['startup_histograms'])
        for histogram in run['startup_histograms']['histograms'].values():
            add('histogram', histogram)
        if run['discard']:
            add('discard', run['discard'])
            for item in run['discard']['refused_tabs']:
                add('refused_tab', item)
        for name in bench.STATES:
            state = run[name]
            if not state:
                continue
            add('state', state)
            for value in state['by_type'].values():
                add('by_type', value)
            for item in state['per_process']:
                add('per_process', item)
            for item in state['unreadable']:
                add('unreadable', item)
            add('renderer_check', state['renderer_check'])
            add('machine_memory', state['machine_memory'])
            for snapshot in state['machine_memory'].values():
                add('memory_snapshot', snapshot)
            if state.get('chromium'):
                add('chromium', state['chromium'])
                for item in state['chromium']['processes']:
                    add('chromium_process', item)
            if state.get('discards_page'):
                add('discards_page', state['discards_page'])
                add('window', state['discards_page'].get('window'))
    return found


class SchemaTests(unittest.TestCase):
    KINDS = {'report', 'method', 'machine', 'app', 'build', 'size', 'median', 'app_stats', 'excluded', 'summary',
             'verdict', 'run', 'launch', 'stop', 'conditions', 'display', 'thermal', 'time_machine', 'spotlight',
             'memory_snapshot', 'startup_histograms', 'histogram', 'state', 'by_type', 'per_process', 'unreadable',
             'renderer_check', 'machine_memory', 'chromium', 'chromium_process', 'discards_page', 'window', 'discard',
             'refused_tab'}

    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as temp:
            template, _ = make_template(temp)
            app, out = make_app(temp), Path(temp) / 'report.json'
            browser = FakeBrowser()
            with running(browser), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                cls.status = bench.main(['--app', str(app), '--compare-app', str(app), '--profile-template',
                                         str(template), '--runs', '2', '--tabs', '3', '--settle', '0', '--discard', '2',
                                         '--bootstrap', '20', '--out', str(out)], host=FakeRunHost(browser))
            cls.report = json.loads(out.read_text())
            cls.temp = temp

    def test_a_faked_comparison_run_through_main_is_valid_and_well_formed(self):
        self.assertEqual(self.status, 0)
        self.assertEqual(bench.validate_report(self.report), [])
        self.assertEqual([r['app'] for r in self.report['runs']], ['A', 'B', 'A', 'B'])
        self.assertTrue(all(r['valid'] for r in self.report['runs']), [r['invalid_reasons'] for r in self.report['runs']])
        self.assertEqual(self.report['comparison']['debug_endpoint_ms']['n_a'], 2)
        text = json.dumps(self.report)
        for private in (PRIVATE_TITLE, 'private.example', 'inbox', self.temp, 'Bench page'):
            self.assertNotIn(private, text)

    def test_every_written_key_is_documented_under_its_object(self):
        documented, written = documented_schema(), written_keys(self.report)
        self.assertEqual(set(documented), self.KINDS)
        for kind, keys in written.items():
            with self.subTest(object=kind):
                self.assertIn(kind, documented)
                self.assertEqual(sorted(keys - documented[kind]), [])
        for kind, keys in (('report', bench.REPORT_KEYS), ('run', bench.RUN_KEYS), ('state', bench.STATE_KEYS),
                           ('summary', bench.SUMMARY_KEYS), ('verdict', bench.VERDICT_KEYS)):
            self.assertEqual(sorted(set(keys) - documented[kind]), [], kind)

    def test_the_verdict_words_in_the_docstring_are_the_ones_the_code_writes(self):
        self.assertEqual(re.findall(r'"([^"]+)"', schema_bodies()['verdict']),
                         ['real', 'real (zero spread)', 'within noise', 'no difference', 'not judged: <why>'])
        self.assertEqual(bench.VERDICT_WORDS, ('real', 'real (zero spread)', 'within noise', 'no difference'))
        statistics_paragraph = bench.__doc__.split('Statistics, per app')[1].split('Output:')[0]
        for word in ('"no difference"', '"real (zero spread)"'):
            self.assertIn(word, ' '.join(statistics_paragraph.split()))
        written = {bench.compare([100] * 3, [110] * 3)['verdict'], bench.compare([1, 2, 3], [1, 2, 3])['verdict'],
                   bench.compare([100, 101, 99], [101, 102, 100])['verdict'],
                   bench.compare([100, 101, 99], [120, 121, 119])['verdict']}
        self.assertEqual(written, set(bench.VERDICT_WORDS))

    def test_the_schema_parser_does_not_match_by_substring(self):
        documented = documented_schema()
        self.assertNotIn('footprint', documented['state'])  # only footprint_mib is a key; a substring is not
        self.assertNotIn('tabs_after', documented['discard'])
        self.assertIn('tabs', documented['state'])


class WaitTests(unittest.TestCase):
    def test_wait_for_returns_the_value_and_swallows_errors(self):
        calls = []

        def predicate():
            calls.append(1)
            if len(calls) < 3:
                raise RuntimeError('not yet')
            return 'ready'
        elapsed, value = bench.wait_for(predicate, 2, step=0.001)
        self.assertEqual(value, 'ready')
        self.assertIsNotNone(elapsed)
        self.assertEqual(bench.wait_for(lambda: False, 0.05, step=0.01), (None, None))


if __name__ == '__main__':
    unittest.main()
