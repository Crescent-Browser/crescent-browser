#!/usr/bin/env python3
"""Measure a built Crescent Browser.app: startup the way people see it, and memory by physical footprint.

  python3 tools/benchmark_browser.py --app "<Crescent Browser.app>" --profile-template <user-data dir> --out result.json
  python3 tools/benchmark_browser.py --app A.app --compare-app B.app --profile-template <dir> --out ab.json   (A B A B ...)
  python3 tools/benchmark_browser.py --compare a.json b.json                                    (two saved reports, offline)

It follows the shared harness PR of docs/plans/startup.md and docs/plans/memory.md. Each run copies the profile template
to a temporary folder and starts the app there on a loopback debugging port. The template is never modified. It must
hold no links or special files: Chromium's Singleton* links (which point at a live browser) are left out of the copy,
and any other link refuses the template before anything is launched. The copy's saved sessions are deleted only through
paths that stay inside the copy. A run records:
  - the launch method: `--launch exec` (the default) runs the executable named by CFBundleExecutable; `--launch open` runs
    `open -n <full path>`, through launchd, the way people launch it. An exec'd browser inherits the terminal's privacy
    grants and its Developer Tools exemption. An open'd browser is found by this run's own --user-data-dir (whatever its
    argv[0], which App Translocation changes) and a start time after the launch; if it is never found, it is closed with
    Browser.close over the endpoint that answered. A browser that may still be running makes the run invalid, says so in
    the JSON (`stop`), keeps its temporary folder and is named on stderr;
  - conditions before and after the run: screen lock, display sleep, thermal state (`pmset -g therm`; output with no
    recognised level, as on Apple silicon, leaves it unverified, with the raw lines kept), Low Power Mode, power source,
    Time Machine (`tmutil status`), Spotlight (`mdutil -s /`, and the CPU of its processes), load average, the display
    count, scale and refresh rate, VoiceOver, whether the terminal is allowed Developer Tools, and memory pressure and
    swap. The machine model and OS build are recorded once;
  - startup: ms from launch until the debugging endpoint answers (`debug_endpoint_ms`, formerly `devtools_ms`) and until
    a first page target exists, and Chromium's own `Startup.` histograms (Browser.getHistograms), read once, at least 10 s
    after launch and only after every tab is open. On Mac they are timed from application start (ChromeMain, after the
    framework's dlopen), so the tool adds the exact sum of `Startup.LoadTime.ProcessCreateToApplicationStart` to report
    each one from process creation as well. A missing histogram is data: it is listed under `missing`, never an error;
  - memory in up to three states (first window; --tabs tabs open; --discard N of them discarded), each --settle seconds
    after the change, then --samples readings --sample-interval apart (the median is reported). Per process: physical
    footprint and lifetime maximum footprint (`ri_phys_footprint`, `ri_lifetime_max_phys_footprint` from
    proc_pid_rusage(RUSAGE_INFO_V4); EPERM is recorded, not fatal), classified from its command line. The gate number is
    the sum of footprints (`footprint_mib`). `lifetime_max_footprint_mib` is the sum of per-process lifetime peaks (peaks
    taken at different times), not a peak of the total. RSS stays only for continuity. `footprint -j` adds a
    de-duplicated total, which is null (with `dedup_note`) whenever footprint reported errors or covered other processes
    than the ones asked for. chrome://discards adds Chromium's own private footprint per process
    (getProcessMemoryDumps) where the build has it. The memory plan's method is --settle 300 --samples 6
    (`memory_plan_settle` says whether a report used it);
  - pages: tab N opens http://benchN.test:<port>/, a static page of tests/fixtures/bench-pages (50-300 KiB, an image,
    CSS and a little script; written by tools/make_bench_pages.py) from a loopback server, through
    --host-resolver-rules. Every other host fails to resolve (unless --allow-network), so a run makes no external
    requests. Each benchN.test is its own registrable domain, so each live benchmark tab must have a renderer of its
    own. Where Chromium's dumps are available the check reads their main frames: every live benchmark tab is a main
    frame somewhere, and no renderer hosts two. Otherwise it falls back to the weaker process count (labelled as such),
    renderers = live tabs + contents outside tabs that run in a renderer (such as a preloaded WebUI) + at most one spare.
    The strong check counts frames from processDescriptions (the complete list), and is not used (the weaker one is,
    with a note) when Chromium says its dumps were incomplete or no renderer has a description;
  - discards the way the product will make them: chrome://discards is opened in a second (background) window after every
    tab is open, discardById is called with --reason proactive (the default, what an automatic unload uses) or external,
    and the window is closed before the next state settles. discardById ignores recent visibility, so it succeeds where
    the product's own automatic unload would wait 10 minutes after a tab was last visible; Chromium's "Tab is recently
    visible" is therefore never given as the cause of a refusal. chrome://discards is an internal debugging page: each
    run's own copy of Local State turns those on (`internal_only_uis_enabled`), or Chromium shows
    chrome://debug-webuis-disabled instead. The browser-level DevTools session opened for the histograms stays attached
    until the run ends, so the after-discard state carries a little DevTools overhead (no web page is ever attached).
A run is never dropped. It is marked invalid, with its reasons, when the screen was locked or the session was not on the
console, the display slept, there was a thermal warning, a backup was running, memory pressure left normal or swap grew
during a state, the page was hidden, the display scale differed from --reference-scale, the renderer check failed, a page
was not served, the endpoint never answered, a browser may still be running, or the run failed. Statistics use valid
runs and list the runs they left out.

Statistics, per app and metric: median, IQR (inclusive quartiles), minimum, MAD and a percentile bootstrap 95% interval
of the median (--bootstrap resamples, seeded by --seed: the same data always gives the same interval). MAD is UNSCALED:
the plain median absolute deviation, not multiplied by 1.4826, because the plan says "3 x MAD"; the owner may choose a
scaled MAD later. The first run is never dropped; its value is shown next to the median without it. With --compare-app
the two builds run alternately, A B A B ..., 30 runs each unless --runs says otherwise, and a difference is called real
only when |median B - median A| > max(5% of median A, 3 x the larger MAD). Equal medians are "no difference"; a passing
difference with zero spread on both sides is "real (zero spread)". With --compare, runs from a schema 1 report were never
checked for a locked screen or other conditions (the memory plan says they probably were taken locked): they are counted
and flagged, and a side made only of them gets no verdict. Arc is never launched by this tool: --arc only reads its
installed size, and an app with Arc's bundle identifier is refused.

Output: the JSON report is written to --out and a short table is printed; without --out the JSON goes to stdout as before
and the table to stderr. The report holds no absolute paths, user names, page titles, Chromium process descriptions, or
URLs other than the benchN.test pages and browser pages (chrome://name); a tab the template brought appears at most as
its URL scheme. No exception or command output text reaches the report or stdout: a failure is recorded as its type and
a fixed description of the step that failed, and the full text goes to stderr only. Extra --flag switches are recorded
by name, never with their values, and the app by its bundle name, never its folder.

JSON schema (schema_version 2). One line per object, `<object>: <key>, <key> (note), ...`, continued on lines indented
further; the tests check that every key the tool writes is listed under its object.
  report: schema_version, tool, created (UTC), method, machine, apps ({A, B} to an app), build (app A's, as before),
    size (app A's, as before), runs (a list of run), median (app A, valid runs: the old keys), stats ({A, B} to an
    app_stats), comparison ({metric} to a verdict; null without B), not_measured, caveat, arc_installed (only with --arc)
  method: launch, order, runs_per_app, settle_s, samples, sample_interval_s, tabs, discard, discard_reason,
    host_resolver_rules, window, flags (switch names only, never their values), histogram_query, memory_metric,
    statistics (says MAD is unscaled),
    memory_plan_settle, runs_below_plan, reference_scale, local_state ({pref} to its value), sources (only with --compare)
  machine: arch, macos, cpus, model, os_build, cpu, memory_gib
  app: label, name (the bundle's own name, never its folder), bundle_id, version, executable, build, size
  build: component_build, official_build, args
  size: mib, files, executables_and_libraries, component_libraries_outside_bundle_mib (component builds only),
    component_libraries_outside_bundle (component builds only)
  median: debug_endpoint_ms, first_page_target_ms, rss_mib_first_window, rss_mib_with_tabs, processes_with_tabs,
    footprint_mib_first_window, footprint_mib_with_tabs, footprint_mib_after_discard, runs (what the medians cover)
  app_stats: label, runs, valid_runs, unchecked_runs (schema 1 runs), excluded (a list of excluded), metrics ({metric} to
    a summary)
  excluded: order_index, reasons
  summary: n, median, q1, q3, iqr, min, max, mad (unscaled), ci95, first_run, median_without_first_run
  verdict: n_a, n_b, unchecked_a, unchecked_b, median_a, median_b, difference, difference_pct, threshold, real (true,
    false, or null when not judged), verdict (one of "real", "real (zero spread)", "within noise", "no difference", or
    "not judged: <why>"), ci95_difference, enough_runs, note (when unchecked runs are counted)
  run: app, label, order_index, app_run_index, first_of_app, conditions_checked (false for schema 1 runs), launch, valid,
    invalid_reasons, unverified, conditions ({before, after} to a conditions), debug_endpoint_ms, first_page_target_ms,
    startup_histograms, memory_first_window (a state), tab_open_ms_median, memory_with_tabs (a state), discard,
    memory_after_discard (a state), pages_served ({host} to documents served), leftover_helpers_stopped, stop, error
  launch: method, launch_to_process_create_ms
  stop: how, leftover_helpers_stopped, browser_may_still_run, note (only when it may still run)
  conditions: screen_locked, on_console, display, thermal, low_power_mode, power_source, time_machine, spotlight,
    voiceover_running, load_average, developer_tools, memory (a memory_snapshot)
  display: asleep, count, main_scale, refresh_hz
  thermal: thermal_warning_level, performance_warning_level, cpu_speed_limit, warning (null: unverified), raw (the trimmed
    lines of pmset -g therm)
  time_machine: running, phase
  spotlight: indexing_enabled, mds_cpu_percent
  memory_snapshot: pressure_level, pressure, swap_used_mib, swap_total_mib, free_mib, screen_locked (in states only)
  startup_histograms: read_at_ms, process_create_to_application_start_ms, histograms ({name} to a histogram), missing,
    temperature, temperature_note, first_web_contents_finish_reason
  histogram: count, sum, value (the exact single sample), mean, from_process_create_ms, sample (enumerations), label
    (enumerations)
  state: processes, rss_mib, footprint_mib (the gate), lifetime_max_footprint_mib, lifetime_max_footprint_note,
    samples_footprint_mib, by_type ({type} to a by_type), per_process (a list), unreadable (a list), dedup_total_mib,
    dedup_note, live_tabs, other_contents, target_types ({DevTools target type} to a count), renderer_check,
    machine_memory, page_hidden, chromium (null where not read), chromium_note, settle_s, tab_states ({state} to a
    count), discards_page, tabs (memory_with_tabs only)
  by_type: processes, footprint_mib, rss_mib
  per_process: pid, type, footprint_kib, lifetime_max_footprint_kib, rss_kib
  unreadable: pid, type, error
  renderer_check: method (the strong or the weaker check), ok, renderers, live_tabs (weaker), other_contents (weaker),
    spare (weaker), renderers_with_bench_pages (strong), bench_main_frames (strong), live_bench_tabs (strong),
    shared_renderers (strong), note (why the strong check could not be used)
  machine_memory: before (a memory_snapshot), after (a memory_snapshot)
  chromium: success, processes (a list of chromium_process), private_footprint_mib
  chromium_process: index, type, role, service (a Chromium service name), bench_main_frames, bench_hosts (exact
    benchN.test names only), private_footprint_kib, resident_kib, shared_footprint_kib, allocators_kib ({allocator} to
    KiB)
  discards_page: visibility_state, device_pixel_ratio, window, errors
  window: how, separate_window
  discard: reason, wanted, requested, discarded, refused, refused_tabs (a list of refused_tab), refusal_reasons ({reason}
    to a count), fell_short, reasons_note
  refused_tab: url, state, reasons, reasons_left_out (only "Tab is recently visible", which discardById ignores)
Process types: browser (the process this tool started, no --type), gpu (--type=gpu-process), network_storage
(--utility-sub-type=network.mojom.NetworkService or storage.*), utility (any other --type=utility), renderer
(--type=renderer), extension (--extension-process), other (any other --type, or a child without one, such as the crash
handler).

Everything macOS-specific is behind MacHost, which the tests replace. Only processes this tool started are read or
stopped: the exact pid and its descendants by parent pid, checked against their start time; nothing is matched or
killed by name. Budgets that need a person, the outside stopwatch or an Arc that runs are listed as not measured.
"""
import argparse
import base64
import collections
import ctypes
import datetime
import errno
import hashlib
import http.server
import json
import os
from pathlib import Path
import platform
import plistlib
import random
import re
import shutil
import signal
import socket
import statistics
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
PAGES_DIR = ROOT / 'tests' / 'fixtures' / 'bench-pages'
PAGE_COUNT = 10
SCHEMA_VERSION = 2
MIB = 1048576
ARC_BUNDLE_IDS = frozenset({'company.thebrowser.Browser'})
STATES = ('memory_first_window', 'memory_with_tabs', 'memory_after_discard')
PLAN_SETTLE_S, PLAN_SAMPLES, PLAN_COMPARE_RUNS = 300, 6, 30
WINDOW = (1440, 900)
NOT_MEASURED = [
    'Window on screen, sidebar painted and sidebar responding (the outside stopwatch, startup plan PR 2)',
    'Space switch / Profile switch (needs the UI driven by a person or a foreground session)',
    'Command bar keystroke to results with 100k history entries (same)',
    'Energy over an hour (needs powermetrics and a fixed script)',
    'Crash-free sessions (needs field data)',
    'Every Arc baseline: this tool never launches Arc; only its installed size can be read (--arc)',
]


# ----------------------------------------------------------------------------------------------------------------------
# The bundle


def bundle_info(app):
    """The app's Info.plist as a dict ({} when it is missing or unreadable)."""
    path = Path(app) / 'Contents' / 'Info.plist'
    try:
        with path.open('rb') as handle:
            info = plistlib.load(handle)
        return info if isinstance(info, dict) else {}
    except (OSError, plistlib.InvalidFileException, ValueError):
        return {}


def bundle_executable(app, info=None):
    """Contents/MacOS/<CFBundleExecutable>, which is what launchd starts."""
    info = bundle_info(app) if info is None else info
    name = info.get('CFBundleExecutable')
    if not isinstance(name, str) or not name or '/' in name:
        raise ValueError(f'{Path(app).name} has no CFBundleExecutable in Contents/Info.plist')
    path = Path(app) / 'Contents' / 'MacOS' / name
    if not path.is_file():
        raise ValueError(f'{Path(app).name}: Contents/MacOS/{name} (CFBundleExecutable) does not exist')
    return path


def refuse_arc(app, info):
    """This tool never launches Arc."""
    if info.get('CFBundleIdentifier') in ARC_BUNDLE_IDS or Path(app).name == 'Arc.app':
        raise SystemExit(f'{Path(app).name} is Arc: this tool never launches Arc (use --arc for its installed size).')


def app_identity(app, label, info):
    app = Path(app)
    return {'label': label, 'name': app.name,
            'bundle_id': info.get('CFBundleIdentifier'), 'version': info.get('CFBundleShortVersionString'),
            'executable': f"Contents/MacOS/{info.get('CFBundleExecutable')}"}


def bundle_size(app):
    app = Path(app)
    total, files, macho = 0, 0, 0
    for path in app.rglob('*'):
        if path.is_symlink() or not path.is_file():
            continue
        files += 1
        total += path.stat().st_size
        if path.suffix in ('.dylib', '') and os.access(path, os.X_OK):
            macho += 1
    return {'mib': round(total / MIB, 1), 'files': files, 'executables_and_libraries': macho}


def build_kind(app):
    """Development build or not, from the out directory's args.gn when the app sits in one."""
    for parent in Path(app).resolve().parents:
        args = parent / 'args.gn'
        if args.is_file():
            text = args.read_text()
            return {'component_build': 'is_component_build = true' in text.replace('=', ' = ').replace('  ', ' ') or
                    'is_component_build=true' in text,
                    'official_build': 'is_official_build=true' in text.replace(' ', ''),
                    'args': str(args.name)}
    return {'component_build': None, 'official_build': None, 'args': None}


def component_libraries(app):
    """A component build keeps its libraries beside the app, not inside it: they count towards the size it needs."""
    if not build_kind(app)['component_build']:
        return {}
    libraries = [p for p in Path(app).resolve().parent.glob('*.dylib') if p.is_file()]
    return {'component_libraries_outside_bundle_mib': round(sum(p.stat().st_size for p in libraries) / MIB, 1),
            'component_libraries_outside_bundle': len(libraries)}


# ----------------------------------------------------------------------------------------------------------------------
# Processes: the table, the tree this tool started, and the memory plan's classification

PS_COMMAND = ['ps', '-axww', '-o', 'pid=,ppid=,rss=,command=']


def parse_ps(text):
    """`ps -axo pid=,ppid=,rss=,command=` -> {pid: (ppid, rss_kib, command)}."""
    table = {}
    for line in text.splitlines():
        parts = line.split(None, 3)
        if len(parts) < 3 or not all(p.isdigit() for p in parts[:3]):
            continue
        table[int(parts[0])] = (int(parts[1]), int(parts[2]), parts[3] if len(parts) > 3 else '')
    return table


def tree_of(table, root_pid):
    """The root and every descendant."""
    children = {}
    for pid, (ppid, _, _) in table.items():
        children.setdefault(ppid, []).append(pid)
    found, stack = [], [root_pid]
    while stack:
        pid = stack.pop()
        if pid in table and pid not in found:
            found.append(pid)
            stack.extend(children.get(pid, []))
    return found


def tree_memory(root_pid, run=subprocess.check_output):
    table = parse_ps(run(PS_COMMAND, text=True))
    pids = tree_of(table, root_pid)
    return {'processes': len(pids), 'rss_mib': round(sum(table[p][1] for p in pids) / 1024, 1)}


def classify(command, is_root):
    """The memory plan's table, from a command line. Switches never contain spaces, so whitespace splits them."""
    tokens = command.split()
    if '--extension-process' in tokens:
        return 'extension'
    kind = next((t[len('--type='):] for t in tokens if t.startswith('--type=')), None)
    if kind is None:
        return 'browser' if is_root else 'other'
    if kind == 'gpu-process':
        return 'gpu'
    if kind == 'utility':
        sub = next((t[len('--utility-sub-type='):] for t in tokens if t.startswith('--utility-sub-type=')), '')
        return 'network_storage' if sub == 'network.mojom.NetworkService' or sub.startswith('storage.') else 'utility'
    if kind == 'renderer':
        return 'renderer'
    return 'other'


# ----------------------------------------------------------------------------------------------------------------------
# Footprint

RUSAGE_INFO_V4 = 4
RUSAGE_V4_FIELDS = (
    'user_time', 'system_time', 'pkg_idle_wkups', 'interrupt_wkups', 'pageins', 'wired_size', 'resident_size',
    'phys_footprint', 'proc_start_abstime', 'proc_exit_abstime', 'child_user_time', 'child_system_time',
    'child_pkg_idle_wkups', 'child_interrupt_wkups', 'child_pageins', 'child_elapsed_abstime', 'diskio_bytesread',
    'diskio_byteswritten', 'cpu_time_qos_default', 'cpu_time_qos_maintenance', 'cpu_time_qos_background',
    'cpu_time_qos_utility', 'cpu_time_qos_legacy', 'cpu_time_qos_user_initiated', 'cpu_time_qos_user_interactive',
    'billed_system_time', 'serviced_system_time', 'logical_writes', 'lifetime_max_phys_footprint', 'instructions',
    'cycles', 'billed_energy', 'serviced_energy', 'interval_max_phys_footprint', 'runnable_time')
RUSAGE_V4_FORMAT = '<16s%dQ' % len(RUSAGE_V4_FIELDS)  # struct rusage_info_v4, <sys/resource.h>
RUSAGE_V4_SIZE = struct.calcsize(RUSAGE_V4_FORMAT)


def parse_rusage_v4(raw):
    """The bytes of a struct rusage_info_v4 -> {field name without ri_: value}."""
    values = struct.unpack_from(RUSAGE_V4_FORMAT, raw)
    return dict(zip(RUSAGE_V4_FIELDS, values[1:]))


def parse_footprint_json(data):
    """`footprint -j` output -> its de-duplicated total (shared memory counted once) and per-pid footprints."""
    unit = data.get('bytes per unit') or 1
    total = data.get('total footprint')
    per_pid = {p['pid']: round(p.get('footprint', 0) * unit / 1024) for p in data.get('processes') or [] if 'pid' in p}
    return {'total_mib': None if total is None else round(total * unit / MIB, 1), 'per_pid_kib': per_pid,
            'errors': len(data.get('errors') or [])}


# ----------------------------------------------------------------------------------------------------------------------
# What macOS is asked: everything behind one class the tests replace


class MacHost:
    """The machine. Every method that needs macOS is here; nothing else in this file calls it directly."""

    def __init__(self):
        self._libc = None
        self._timebase = None

    def run(self, command, timeout=30):
        """A read-only command's standard output ('' when it fails)."""
        try:
            return subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                                  timeout=timeout).stdout
        except (OSError, subprocess.SubprocessError):
            return ''

    def ps(self):
        return self.run(PS_COMMAND)

    def libc(self):
        if self._libc is None:
            libc = ctypes.CDLL('/usr/lib/libSystem.B.dylib', use_errno=True)
            libc.proc_pid_rusage.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
            libc.proc_pid_rusage.restype = ctypes.c_int
            libc.mach_absolute_time.restype = ctypes.c_uint64
            self._libc = libc
        return self._libc

    def rusage(self, pid):
        """proc_pid_rusage(RUSAGE_INFO_V4): needs no root for this user's processes; {'error': 'EPERM'} for others."""
        buffer = ctypes.create_string_buffer(RUSAGE_V4_SIZE)
        ctypes.set_errno(0)
        if self.libc().proc_pid_rusage(int(pid), RUSAGE_INFO_V4, buffer) != 0:
            code = ctypes.get_errno()
            return {'error': errno.errorcode.get(code, str(code))}
        return parse_rusage_v4(buffer.raw)

    def abs_now(self):
        return self.libc().mach_absolute_time()

    def abs_to_ms(self, ticks):
        if self._timebase is None:
            class Timebase(ctypes.Structure):
                _fields_ = [('numer', ctypes.c_uint32), ('denom', ctypes.c_uint32)]
            timebase = Timebase()
            self.libc().mach_timebase_info(ctypes.byref(timebase))
            self._timebase = (timebase.numer, timebase.denom)
        return ticks * self._timebase[0] / self._timebase[1] / 1e6

    def display(self):
        """CoreGraphics: whether the main display sleeps, how many are active, its backing scale and refresh rate."""
        result = {'asleep': None, 'count': None, 'main_scale': None, 'refresh_hz': None}
        try:
            cg = ctypes.CDLL('/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics')
            cg.CGMainDisplayID.restype = ctypes.c_uint32
            cg.CGDisplayIsAsleep.argtypes = [ctypes.c_uint32]
            cg.CGDisplayIsAsleep.restype = ctypes.c_uint32
            cg.CGGetActiveDisplayList.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p]
            cg.CGDisplayCopyDisplayMode.argtypes = [ctypes.c_uint32]
            cg.CGDisplayCopyDisplayMode.restype = ctypes.c_void_p
            for name, kind in (('CGDisplayModeGetRefreshRate', ctypes.c_double),
                               ('CGDisplayModeGetPixelWidth', ctypes.c_size_t),
                               ('CGDisplayModeGetWidth', ctypes.c_size_t)):
                getattr(cg, name).argtypes = [ctypes.c_void_p]
                getattr(cg, name).restype = kind
            cg.CGDisplayModeRelease.argtypes = [ctypes.c_void_p]
            main = cg.CGMainDisplayID()
            result['asleep'] = bool(cg.CGDisplayIsAsleep(main))
            ids, count = (ctypes.c_uint32 * 32)(), ctypes.c_uint32(0)
            if cg.CGGetActiveDisplayList(32, ids, ctypes.byref(count)) == 0:
                result['count'] = count.value
            mode = cg.CGDisplayCopyDisplayMode(main)
            if mode:
                width = cg.CGDisplayModeGetWidth(mode)
                result['refresh_hz'] = round(cg.CGDisplayModeGetRefreshRate(mode), 2)
                result['main_scale'] = round(cg.CGDisplayModeGetPixelWidth(mode) / width, 3) if width else None
                cg.CGDisplayModeRelease(mode)
        except (OSError, AttributeError):
            pass
        return result

    def developer_tools(self):
        """Whether the process responsible for this tool (the terminal) is in Privacy & Security > Developer Tools.

        TCCAccessPreflight only reads the decision; it never asks. 0 is granted and 1 denied (WebKit's TCCSPI.h)."""
        try:
            cf = ctypes.CDLL('/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation')
            cf.CFStringCreateWithCString.restype = ctypes.c_void_p
            cf.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
            cf.CFRelease.argtypes = [ctypes.c_void_p]
            tcc = ctypes.CDLL('/System/Library/PrivateFrameworks/TCC.framework/TCC')
            tcc.TCCAccessPreflight.restype = ctypes.c_int
            tcc.TCCAccessPreflight.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
            service = cf.CFStringCreateWithCString(None, b'kTCCServiceDeveloperTool', 0x08000100)
            try:
                answer = tcc.TCCAccessPreflight(service, None)
            finally:
                cf.CFRelease(service)
        except (OSError, AttributeError):
            return 'unknown'
        return {0: 'granted', 1: 'denied'}.get(answer, f'unknown ({answer})')

    def load_average(self):
        try:
            return [round(x, 2) for x in os.getloadavg()]
        except OSError:
            return None

    def footprint_total(self, pids, scratch):
        """`footprint -j` over exactly these pids: {total_mib, per_pid_kib, errors}, or {error}."""
        if not pids or not shutil.which('footprint'):
            return {'error': 'footprint is not available'}
        out = Path(scratch) / f'footprint-{time.monotonic_ns()}.json'
        command = ['footprint', '-j', str(out)]
        for pid in pids:
            command += ['-p', str(pid)]
        try:
            subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
            return parse_footprint_json(json.loads(out.read_text()))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            return {'error': f'footprint failed: {type(error).__name__}'}


# ----------------------------------------------------------------------------------------------------------------------
# Conditions: parsers for each command's output, then one reader


def _first_int(pattern, text):
    match = re.search(pattern, text, re.IGNORECASE | re.MULTILINE)
    return int(match.group(1)) if match else None


def parse_sysctl(text):
    """`sysctl a b c` -> {name: value string}."""
    values = {}
    for line in text.splitlines():
        if ':' in line:
            name, value = line.split(':', 1)
            values[name.strip()] = value.strip()
    return values


def parse_swapusage(value):
    """`total = 3072.00M  used = 2015.31M  free = 1056.69M  (encrypted)` -> MiB."""
    found = dict(re.findall(r'(total|used|free) = ([\d.]+)M', value or ''))
    return {key: float(found[key]) if key in found else None for key in ('total', 'used', 'free')}


PRESSURE = {1: 'normal', 2: 'warn', 4: 'critical'}  # kern.memorystatus_vm_pressure_level


def memory_from_sysctl(values):
    level = values.get('kern.memorystatus_vm_pressure_level')
    level = int(level) if level and level.isdigit() else None
    swap = parse_swapusage(values.get('vm.swapusage'))
    pages, page_size = values.get('vm.page_free_count'), values.get('hw.pagesize')
    free = round(int(pages) * int(page_size) / MIB, 1) if pages and page_size and pages.isdigit() and page_size.isdigit() \
        else None
    return {'pressure_level': level, 'pressure': None if level is None else PRESSURE.get(level, f'level {level}'),
            'swap_used_mib': swap['used'], 'swap_total_mib': swap['total'], 'free_mib': free}


def parse_pmset_therm(text):
    """`pmset -g therm`: a warning when a thermal or performance warning level above 0, or a CPU speed limit below 100,
    is printed. Only a printed number counts: "No thermal warning level has been recorded" (all Apple silicon prints)
    is not a level, so output without one leaves the state unverified (warning null). The trimmed lines are kept."""
    lower = (text or '').lower()
    thermal = _first_int(r'^(?!.*\bno thermal warning level\b).*thermal warning level[^0-9\n]*(\d+)', lower)
    performance = _first_int(r'^(?!.*\bno performance warning level\b).*performance warning level[^0-9\n]*(\d+)', lower)
    speed = _first_int(r'cpu_speed_limit\s*=\s*(\d+)', lower)
    if thermal is None and performance is None and speed is None:
        warning = None
    else:
        warning = bool((thermal or 0) > 0 or (performance or 0) > 0 or (speed is not None and speed < 100))
    raw = [line if THERMAL_LINE.match(line) else 'a line of another form, left out'
           for line in (' '.join(part.split()) for part in (text or '').splitlines()) if line][:12]
    return {'thermal_warning_level': thermal, 'performance_warning_level': performance, 'cpu_speed_limit': speed,
            'warning': warning, 'raw': raw}


def parse_pmset_settings(text):
    """`pmset -g` -> Low Power Mode on or off (only the number is kept: the line can name other processes)."""
    value = _first_int(r'^\s*lowpowermode\s+(\d+)', text or '')
    return None if value is None else value != 0


POWER_SOURCES = ('AC Power', 'Battery Power', 'UPS Power')


def parse_pmset_batt(text):
    match = re.search(r"Now drawing from '([^']+)'", text or '')
    if not match:
        return None
    return match.group(1) if match.group(1) in POWER_SOURCES else 'other'


THERMAL_LINE = re.compile(r'^(Note: No [A-Za-z ]+ has been recorded'
                          r'|[0-9][0-9 :+-]+ [A-Za-z ]+notif[a-z]*'
                          r'|[A-Za-z_]+ *= *-?[0-9]+'
                          r'|(Thermal|Performance) warning level[a-z ]*[0-9]+\.?)$')


def parse_tmutil_status(text):
    """`tmutil status` -> whether a backup runs (destination names are never kept)."""
    running = _first_int(r'^\s*Running\s*=\s*"?(\d+)"?\s*;', text or '')
    phase = re.search(r'^\s*BackupPhase\s*=\s*"?([A-Za-z]+)"?\s*;', text or '', re.MULTILINE)
    return {'running': None if running is None else running != 0, 'phase': phase.group(1) if phase else None}


def parse_mdutil(text):
    lower = (text or '').lower()
    if 'indexing enabled' in lower:
        return True
    if 'indexing disabled' in lower:
        return False
    return None


def parse_ps_comm(text):
    """`ps -axco pcpu=,comm=` -> Spotlight's CPU and whether VoiceOver runs (system processes, not Crescent's)."""
    cpu, voiceover, seen = 0.0, False, False
    for line in (text or '').splitlines():
        parts = line.split(None, 1)
        if len(parts) != 2:
            continue
        try:
            percent = float(parts[0])
        except ValueError:
            continue
        seen = True
        name = parts[1].strip()
        if name.startswith('mds') or name.startswith('mdworker'):
            cpu += percent
        if name == 'VoiceOver':
            voiceover = True
    return {'mds_cpu_percent': round(cpu, 1) if seen else None, 'voiceover': voiceover if seen else None}


def parse_ioreg_root(text, uid=None):
    """`ioreg -n Root -d1 -a` -> this user's session: locked, on the console. User names are never kept."""
    try:
        root = plistlib.loads(text.encode() if isinstance(text, str) else text)
    except Exception:
        return {'screen_locked': None, 'on_console': None}
    if isinstance(root, list):
        root = root[0] if root else {}
    uid = os.getuid() if uid is None and hasattr(os, 'getuid') else uid
    sessions = [s for s in root.get('IOConsoleUsers') or [] if s.get('kCGSSessionUserIDKey') == uid]
    if not sessions:
        return {'screen_locked': None, 'on_console': None}
    on_console = any(bool(s.get('kCGSSessionOnConsoleKey')) for s in sessions)
    locked = bool(root.get('IOConsoleLocked')) or any(bool(s.get('CGSSessionScreenIsLocked')) for s in sessions)
    return {'screen_locked': locked, 'on_console': on_console}


MEMORY_SYSCTLS = ['sysctl', 'kern.memorystatus_vm_pressure_level', 'vm.swapusage', 'vm.page_free_count', 'hw.pagesize']


def read_memory_state(host):
    state = memory_from_sysctl(parse_sysctl(host.run(MEMORY_SYSCTLS)))
    state['screen_locked'] = parse_ioreg_root(host.run(['ioreg', '-n', 'Root', '-d1', '-a']))['screen_locked']
    return state


def read_conditions(host):
    conditions = parse_ioreg_root(host.run(['ioreg', '-n', 'Root', '-d1', '-a']))
    processes = parse_ps_comm(host.run(['ps', '-axco', 'pcpu=,comm=']))
    conditions.update({
        'display': host.display(),
        'thermal': parse_pmset_therm(host.run(['pmset', '-g', 'therm'])),
        'low_power_mode': parse_pmset_settings(host.run(['pmset', '-g'])),
        'power_source': parse_pmset_batt(host.run(['pmset', '-g', 'batt'])),
        'time_machine': parse_tmutil_status(host.run(['tmutil', 'status'])),
        'spotlight': {'indexing_enabled': parse_mdutil(host.run(['mdutil', '-s', '/'])),
                      'mds_cpu_percent': processes['mds_cpu_percent']},
        'voiceover_running': processes['voiceover'],
        'load_average': host.load_average(),
        'developer_tools': host.developer_tools(),
        'memory': memory_from_sysctl(parse_sysctl(host.run(MEMORY_SYSCTLS))),
    })
    return conditions


def read_machine(host):
    values = parse_sysctl(host.run(['sysctl', 'hw.model', 'kern.osversion', 'machdep.cpu.brand_string', 'hw.memsize']))
    memsize = values.get('hw.memsize')
    return {'arch': platform.machine(), 'macos': platform.mac_ver()[0], 'cpus': os.cpu_count(),
            'model': values.get('hw.model'), 'os_build': values.get('kern.osversion'),
            'cpu': values.get('machdep.cpu.brand_string'),
            'memory_gib': round(int(memsize) / 1024 ** 3, 1) if memsize and memsize.isdigit() else None}


# ----------------------------------------------------------------------------------------------------------------------
# Validity: a run is never dropped, it is marked


def invalid_reasons(run, reference_scale=None):
    reasons = []
    conditions = run.get('conditions') or {}
    for when in ('before', 'after'):
        c = conditions.get(when) or {}
        display = c.get('display') or {}
        if c.get('screen_locked'):
            reasons.append(f'screen locked ({when})')
        if c.get('on_console') is False:
            reasons.append(f'session not on the console ({when})')
        if display.get('asleep'):
            reasons.append(f'display asleep ({when})')
        if (c.get('thermal') or {}).get('warning'):
            reasons.append(f'thermal warning ({when})')
        if (c.get('time_machine') or {}).get('running'):
            reasons.append(f'Time Machine backup running ({when})')
        scale = display.get('main_scale')
        if reference_scale is not None and scale is not None and abs(scale - reference_scale) > 1e-6:
            reasons.append(f'display scale {scale} differs from the reference {reference_scale} ({when})')
    for name in STATES:
        state = run.get(name)
        if not state:
            continue
        memory = state.get('machine_memory') or {}
        before, after = memory.get('before') or {}, memory.get('after') or {}
        for when, snapshot in (('before', before), ('after', after)):
            if snapshot.get('pressure') not in (None, 'normal'):
                reasons.append(f"memory pressure {snapshot['pressure']} ({name}, {when})")
            if snapshot.get('screen_locked'):
                reasons.append(f'screen locked ({name}, {when})')
        if before.get('swap_used_mib') is not None and after.get('swap_used_mib') is not None and \
                after['swap_used_mib'] > before['swap_used_mib']:
            reasons.append(f"swap grew by {round(after['swap_used_mib'] - before['swap_used_mib'], 2)} MiB ({name})")
        check = state.get('renderer_check') or {}
        if check.get('ok') is False and 'shared_renderers' in check:
            reasons.append(f"{check['shared_renderers']} renderers host more than one benchmark page, and "
                           f"{check['bench_main_frames']} benchmark main frames for {check['live_bench_tabs']} live "
                           f'benchmark tabs ({name})')
        elif check.get('ok') is False:
            reasons.append(f"{check['renderers']} renderers for {check['live_tabs']} live tabs and "
                           f"{check.get('other_contents') or 0} other contents, not those plus at most one spare ({name})")
        if state.get('page_hidden'):
            reasons.append(f'page hidden ({name})')
    if run.get('debug_endpoint_ms') is None:
        reasons.append('the debugging endpoint never answered')
    missing = [host for host, count in (run.get('pages_served') or {}).items() if not count]
    if missing:
        reasons.append('pages not served: ' + ', '.join(sorted(missing)))
    if (run.get('stop') or {}).get('browser_may_still_run'):
        reasons.append('a browser this run started may still be running')
    if run.get('error'):
        reasons.append(f"run failed: {run['error']}")
    return reasons


def unverified(run):
    """Conditions that could not be read: not invalid, but not checked either."""
    names = set()
    for when in ('before', 'after'):
        c = (run.get('conditions') or {}).get(when) or {}
        if c.get('screen_locked') is None:
            names.add('screen lock')
        if (c.get('display') or {}).get('asleep') is None:
            names.add('display sleep')
        if (c.get('thermal') or {}).get('warning') is None:
            names.add('thermal state')
        if (c.get('time_machine') or {}).get('running') is None:
            names.add('Time Machine')
        if (c.get('memory') or {}).get('pressure') is None:
            names.add('memory pressure')
    return sorted(names)


# ----------------------------------------------------------------------------------------------------------------------
# The page set: benchN.test, each its own site, served from loopback

SITE = re.compile(r'^bench(\d+)\.test$')
PAGE_PATHS = {'/': ('index.html', 'text/html; charset=utf-8'), '/index.html': ('index.html', 'text/html; charset=utf-8'),
              '/style.css': ('style.css', 'text/css'), '/app.js': ('app.js', 'text/javascript'),
              '/image.png': ('image.png', 'image/png')}


def site_host(index):
    return f'bench{index}.test'


def site_url(index, port):
    return f'http://{site_host(index)}:{port}/'


def host_resolver_rules(allow_network=False):
    """benchN.test to loopback; with allow_network False, every other host fails to resolve."""
    rules = ['MAP bench*.test 127.0.0.1']
    if not allow_network:
        rules.append('MAP * ^NOTFOUND')
    return ', '.join(rules)


def page_for_host(host_header):
    """The page a Host header gets: benchN.test serves page N % 10; anything else gets nothing."""
    host = (host_header or '').split(':', 1)[0].strip().lower()
    match = SITE.match(host)
    return int(match.group(1)) % PAGE_COUNT if match else None


def load_pages(pages_dir=PAGES_DIR):
    pages = {}
    for index in range(PAGE_COUNT):
        folder = Path(pages_dir) / f'page{index}'
        pages[index] = {name: (folder / name).read_bytes() for name, _ in set(PAGE_PATHS.values())}
    return pages


class PageServer:
    """A loopback server for the page set. `served` counts documents per bench host."""

    def __init__(self, pages_dir=PAGES_DIR, expected_hosts=()):
        pages = load_pages(pages_dir)
        served = collections.Counter({host: 0 for host in expected_hosts})
        lock = threading.Lock()

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                index = page_for_host(self.headers.get('Host'))
                entry = PAGE_PATHS.get(urllib.parse.urlsplit(self.path).path)
                if index is None or entry is None:
                    body = b'not part of the page set'
                    self.send_response(404)
                    self.send_header('Content-Type', 'text/plain')
                    self.send_header('Content-Length', str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                name, kind = entry
                body = pages[index][name]
                if name == 'index.html':
                    with lock:
                        served[self.headers.get('Host', '').split(':', 1)[0].lower()] += 1
                self.send_response(200)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.send_header('Cache-Control', 'no-store')
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        self.served = served
        self.httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.httpd.daemon_threads = True
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    @property
    def port(self):
        return self.httpd.server_address[1]

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()


# ----------------------------------------------------------------------------------------------------------------------
# DevTools: the HTTP endpoints (no attaching) and a small WebSocket client for the browser target


def cdp_json(port, path):
    with urllib.request.urlopen(f'http://127.0.0.1:{port}{path}', timeout=2) as response:
        return json.loads(response.read())


def cdp_open(port, url):
    request = urllib.request.Request(f'http://127.0.0.1:{port}/json/new?{url}', method='PUT')
    with urllib.request.urlopen(request, timeout=5) as response:
        return json.loads(response.read())


def page_targets(port):
    return [t for t in cdp_json(port, '/json/list') if t.get('type') == 'page']


def wait_for(predicate, timeout, step=0.02):
    start = time.monotonic()
    while time.monotonic() - start < timeout:
        try:
            value = predicate()
            if value:
                return time.monotonic() - start, value
        except Exception:
            pass
        time.sleep(step)
    return None, None


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'


def ws_mask(payload, mask):
    if not payload:
        return payload
    repeated = (mask * (len(payload) // 4 + 1))[:len(payload)]
    return (int.from_bytes(payload, 'big') ^ int.from_bytes(repeated, 'big')).to_bytes(len(payload), 'big')


def ws_frame(payload, opcode=0x1, mask=None):
    """One final WebSocket frame. Clients must mask (RFC 6455 5.3)."""
    header = bytearray([0x80 | opcode])
    bit = 0x80 if mask is not None else 0
    length = len(payload)
    if length < 126:
        header.append(bit | length)
    elif length < 65536:
        header.append(bit | 126)
        header += struct.pack('>H', length)
    else:
        header.append(bit | 127)
        header += struct.pack('>Q', length)
    if mask is not None:
        header += mask
        payload = ws_mask(payload, mask)
    return bytes(header) + payload


def ws_read_frame(read):
    """(fin, opcode, payload) from a function that returns exactly n bytes."""
    first, second = read(2)
    length = second & 0x7F
    if length == 126:
        length = struct.unpack('>H', read(2))[0]
    elif length == 127:
        length = struct.unpack('>Q', read(8))[0]
    mask = read(4) if second & 0x80 else None
    payload = read(length)
    return bool(first & 0x80), first & 0x0F, ws_mask(payload, mask) if mask else payload


class DevToolsError(RuntimeError):
    pass


class DevToolsSession:
    """The browser target's WebSocket (/json/version's webSocketDebuggerUrl). Pages are reached with flat sessions."""

    def __init__(self, url, timeout=30.0, connect=socket.create_connection):
        parts = urllib.parse.urlsplit(url)
        self.sock = connect((parts.hostname, parts.port), timeout)
        self.buffer = b''
        self.next_id = 0
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall((f'GET {parts.path} HTTP/1.1\r\nHost: {parts.hostname}:{parts.port}\r\nUpgrade: websocket\r\n'
                           f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
        head = self._read_until(b'\r\n\r\n')
        status = head.split(b'\r\n', 1)[0].split()
        if len(status) < 2 or status[1] != b'101':
            raise DevToolsError(f'WebSocket upgrade refused: {head[:80]!r}')
        accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest())
        if accept not in head:
            raise DevToolsError('WebSocket upgrade had the wrong accept key')

    def _receive(self):
        data = self.sock.recv(65536)
        if not data:
            raise DevToolsError('the browser closed the DevTools connection')
        self.buffer += data

    def _read(self, count):
        while len(self.buffer) < count:
            self._receive()
        data, self.buffer = self.buffer[:count], self.buffer[count:]
        return data

    def _read_until(self, marker):
        while marker not in self.buffer:
            self._receive()
        end = self.buffer.index(marker) + len(marker)
        data, self.buffer = self.buffer[:end], self.buffer[end:]
        return data

    def send_text(self, text):
        self.sock.sendall(ws_frame(text.encode(), 0x1, os.urandom(4)))

    def receive_text(self):
        parts = []
        while True:
            fin, opcode, payload = ws_read_frame(self._read)
            if opcode == 0x9:
                self.sock.sendall(ws_frame(payload, 0xA, os.urandom(4)))
                continue
            if opcode == 0xA:
                continue
            if opcode == 0x8:
                raise DevToolsError('the browser closed the DevTools connection')
            parts.append(payload)
            if fin:
                return b''.join(parts).decode('utf-8')

    def call(self, method, params=None, session_id=None, timeout=30.0):
        self.next_id += 1
        ident = self.next_id
        message = {'id': ident, 'method': method, 'params': params or {}}
        if session_id:
            message['sessionId'] = session_id
        self.sock.settimeout(timeout)
        self.send_text(json.dumps(message))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            reply = json.loads(self.receive_text())
            if reply.get('id') == ident:
                if 'error' in reply:
                    raise DevToolsError(f"{method}: {reply['error'].get('message')}")
                return reply.get('result', {})
        raise DevToolsError(f'{method}: no answer within {timeout} s')

    def evaluate(self, expression, session_id, timeout=30.0):
        result = self.call('Runtime.evaluate', {'expression': expression, 'awaitPromise': True, 'returnByValue': True},
                           session_id, timeout)
        if 'exceptionDetails' in result:
            details = result['exceptionDetails']
            text = (details.get('exception') or {}).get('description') or details.get('text')
            raise DevToolsError(f'page script failed: {text}')
        return (result.get('result') or {}).get('value')

    def close(self):
        try:
            self.sock.sendall(ws_frame(b'', 0x8, os.urandom(4)))
        except OSError:
            pass
        self.sock.close()


# ----------------------------------------------------------------------------------------------------------------------
# Startup histograms

PROCESS_CREATE_TO_APPLICATION_START = 'Startup.LoadTime.ProcessCreateToApplicationStart'
# Timed from application start (ChromeMain on Mac): startup_metric_utils.cc. NonEmptyPaint3 is timed from the web
# contents start, which is application start unless the embedder records another.
FROM_APPLICATION_START = (
    'Startup.LoadTime.ApplicationStartToChromeMain',
    'Startup.BrowserMessageLoopStartTime',
    'Startup.BrowserMessageLoopStartTime.FirstRun',
    'Startup.BrowserWindowDisplay',
    'Startup.BrowserWindow.FirstPaint',
    'Startup.FirstWebContents.NonEmptyPaint3',
)
STARTUP_HISTOGRAMS = (PROCESS_CREATE_TO_APPLICATION_START,) + FROM_APPLICATION_START + (
    'Startup.CreateFirstProfile',  # a duration (chrome_browser_main.cc), not a point in time
    'Startup.BrowserMessageLoopStartHardFaultCount',
    'Startup.BrowserWindowFirstPaintHardFaultCount',
    'Startup.Temperature',
    'Startup.FirstWebContents.FinishReason',
)
ALTERNATIVES = {'Startup.BrowserMessageLoopStartTime': 'Startup.BrowserMessageLoopStartTime.FirstRun',
                'Startup.BrowserMessageLoopStartTime.FirstRun': 'Startup.BrowserMessageLoopStartTime'}
ENUM_LABELS = {
    'Startup.Temperature': {0: 'cold', 1: 'warm', 2: 'lukewarm', 3: 'undetermined'},
    'Startup.FirstWebContents.FinishReason': {
        0: 'done', 1: 'abandoned: blocking UI', 2: 'abandoned: content hidden', 3: 'abandoned: content destroyed',
        4: 'abandoned: new navigation', 5: 'abandoned: navigation error', 6: 'abandoned: no initially visible content',
        7: 'abandoned: already painted', 8: 'abandoned: non-interactive startup'},
}
HISTOGRAM_WAIT_S = 10.0


def parse_histograms(histograms):
    """Browser.getHistograms' list -> the plan's names, exact values (a single sample's sum) and from-process-create."""
    by_name = {h['name']: h for h in histograms or [] if isinstance(h, dict) and 'name' in h}

    def exact(histogram):
        return histogram.get('sum') if histogram and histogram.get('count') == 1 else None
    process_create = exact(by_name.get(PROCESS_CREATE_TO_APPLICATION_START))
    found, missing = {}, []
    for name in STARTUP_HISTOGRAMS:
        histogram = by_name.get(name)
        if histogram is None:
            if ALTERNATIVES.get(name) not in by_name:
                missing.append(name)
            continue
        count, total = histogram.get('count', 0), histogram.get('sum', 0)
        entry = {'count': count, 'sum': total, 'value': exact(histogram),
                 'mean': round(total / count, 3) if count else None}
        if name in ENUM_LABELS:
            entry['sample'] = entry['value']
            entry['label'] = ENUM_LABELS[name].get(entry['value']) if entry['value'] is not None else None
        if name in FROM_APPLICATION_START:
            entry['from_process_create_ms'] = None if entry['value'] is None or process_create is None else \
                entry['value'] + process_create
        found[name] = entry
    return {'process_create_to_application_start_ms': process_create, 'histograms': found, 'missing': missing,
            'temperature': (found.get('Startup.Temperature') or {}).get('label'),
            'temperature_note': 'uncalibrated on Mac: its thresholds count page-ins',
            'first_web_contents_finish_reason': (found.get('Startup.FirstWebContents.FinishReason') or {}).get('label')}


# ----------------------------------------------------------------------------------------------------------------------
# chrome://discards: tab states, discards, and Chromium's own memory dumps

DISCARDS_URL = 'chrome://discards'
DISCARD_REASONS = {'external': 0, 'proactive': 2}  # mojom.LifecycleUnitDiscardReason (lifecycle_unit_state.mojom)
TAB_STATES = {0: 'active', 3: 'frozen', 5: 'discarded'}  # mojom.LifecycleUnitState
VISIBILITIES = {0: 'hidden', 1: 'occluded', 2: 'visible'}  # discards.mojom.LifecycleUnitVisibility
PROCESS_TYPES = {0: 'other', 1: 'browser', 2: 'renderer', 3: 'gpu', 4: 'utility', 5: 'plugin', 6: 'arc'}
# One evaluation in the discards page. Its own provider remote, so the page's 1 s refresh cannot renumber the tabs between
# reading them and discarding them (GetTabDiscardsInfo numbers them afresh on every call).
DISCARDS_JS = r'''(async () => {
  const discard = __DISCARD__, reason = __REASON__, wantDumps = __DUMPS__;
  const plain = (k, v) => typeof v === 'bigint' ? Number(v) : (v instanceof Map ? Object.fromEntries(v) : v);
  const out = {errors: [], visibility_state: document.visibilityState, device_pixel_ratio: window.devicePixelRatio};
  let provider = null;
  try {
    provider = (await import('chrome://discards/discards.mojom-webui.js')).DetailsProvider.getRemote();
  } catch (e) {
    out.errors.push('own remote: ' + ((e && e.name) || 'Error'));
    try {
      provider = (await import('chrome://discards/discards.js')).getOrCreateDetailsProvider();
    } catch (e2) {
      out.errors.push('page remote: ' + ((e2 && e2.name) || 'Error'));
      const roots = [document];
      while (!provider && roots.length) {
        for (const element of roots.pop().querySelectorAll('*')) {
          const candidate = element.discardsDetailsProvider_;
          if (candidate && typeof candidate.getTabDiscardsInfo === 'function') { provider = candidate; break; }
          if (element.shadowRoot) roots.push(element.shadowRoot);
        }
      }
      if (!provider) return JSON.stringify(out, plain);
    }
  }
  const tabs = async () => (await provider.getTabDiscardsInfo()).infos;
  out.tabs = await tabs();
  if (discard) {
    const ids = out.tabs.filter(t => discard.includes(t.tabUrl)).map(t => t.id);
    out.requested_ids = ids.length;
    await Promise.all(ids.map(id => provider.discardById(id, reason)));
    const deadline = Date.now() + 5000;
    do {
      await new Promise(resolve => setTimeout(resolve, 250));
      out.tabs_after = await tabs();
    } while (Date.now() < deadline && out.tabs_after.some(t => discard.includes(t.tabUrl) && t.state !== 5));
  }
  if (wantDumps) {
    if (typeof provider.getProcessMemoryDumps === 'function') {
      try {
        out.dumps = await provider.getProcessMemoryDumps();
      } catch (e) {
        out.errors.push('dumps: ' + ((e && e.name) || 'Error'));
      }
    } else {
      out.dumps = null;
      out.errors.push('getProcessMemoryDumps is not in this build');
    }
  }
  return JSON.stringify(out, plain);
})()'''


def discards_script(discard_urls=None, reason='proactive', dumps=True):
    return (DISCARDS_JS.replace('__DISCARD__', json.dumps(list(discard_urls) if discard_urls else None))
            .replace('__REASON__', str(DISCARD_REASONS[reason])).replace('__DUMPS__', 'true' if dumps else 'false'))


def is_bench_url(url):
    return bool(SITE.match(urllib.parse.urlsplit(url or '').hostname or ''))


def public_url(url):
    """What the report may say about a URL: a benchN.test URL as it is, a browser page (chrome://, about:) by its name,
    anything else by its scheme only. A tab the template brought never reaches the report by title, host or path."""
    if is_bench_url(url):
        return url
    parts = urllib.parse.urlsplit(url or '')
    if parts.scheme == 'about':
        return f'about:{parts.path}'
    if parts.scheme in ('chrome', 'chrome-untrusted', 'devtools'):
        return f'{parts.scheme}://{parts.hostname or ""}'
    return f'{parts.scheme}:' if parts.scheme else ''


def parse_tabs(infos):
    """getTabDiscardsInfo's infos -> plain tab records (no titles; URLs through public_url)."""
    tabs = []
    for info in infos or []:
        url = info.get('tabUrl') or ''
        tabs.append({'id': info.get('id'), 'url': public_url(url), 'bench': is_bench_url(url),
                     'discards_page': url.startswith(DISCARDS_URL),
                     'state': TAB_STATES.get(info.get('state'), f"state {info.get('state')}"),
                     'visibility': VISIBILITIES.get(info.get('visibility'), f"visibility {info.get('visibility')}"),
                     'can_discard': info.get('canDiscard'),
                     'cannot_discard_reasons': list(info.get('cannotDiscardReasons') or []),
                     'utility_rank': info.get('utilityRank'), 'discard_count': info.get('discardCount'),
                     'auto_discardable': info.get('isAutoDiscardable')})
    return tabs


def choose_discards(tabs, count):
    """The `count` least important bench tabs still loaded, by Chromium's own utility rank. Rank 1 is the least important:
    discards_ui.cc sorts PageNodeSortProxy by ascending importance before numbering (discards.mojom's comment says the
    opposite), and a run confirmed it, ranking the active tab last."""
    candidates = [t for t in tabs if t['bench'] and t['state'] != 'discarded']
    candidates.sort(key=lambda t: (t['utility_rank'] if t['utility_rank'] is not None else 1 << 30, t['url']))
    return [t['url'] for t in candidates[:max(0, count)]]


RECENTLY_VISIBLE = 'Tab is recently visible'  # CannotDiscardReason::kRecentlyVisible, cannot_discard_reason.cc
DISCARD_NOTE = ("chrome://discards' discardById ignores recent visibility, so a PROACTIVE discard here succeeds where the "
                "product's own automatic unload would be refused for 10 minutes after a tab was last visible (Mac). "
                "Chromium computes its cannot-discard reasons with recent visibility on, so 'Tab is recently visible' is "
                "never given as the cause of a refusal; the other reasons are its PROACTIVE eligibility, whatever "
                "--reason was.")


def summarize_discards(wanted, requested, after, reason):
    """How many of the requested tabs were discarded, and Chromium's reasons for the ones it truly refused."""
    by_url = {t['url']: t for t in after}
    discarded = [url for url in requested if (by_url.get(url) or {}).get('state') == 'discarded']
    refused = []
    for url in requested:
        if url in discarded:
            continue
        tab = by_url.get(url)
        reasons = list(tab['cannot_discard_reasons']) if tab else []
        kept = [r for r in reasons if r != RECENTLY_VISIBLE]
        item = {'url': url, 'state': tab['state'] if tab else 'gone', 'reasons': kept or ['no reason given']}
        if len(kept) < len(reasons):
            item['reasons_left_out'] = [RECENTLY_VISIBLE]
        refused.append(item)
    counts = collections.Counter(reason_text for item in refused for reason_text in item['reasons'])
    return {'reason': reason, 'wanted': wanted, 'requested': len(requested), 'discarded': len(discarded),
            'refused': len(refused), 'refused_tabs': refused, 'refusal_reasons': dict(sorted(counts.items())),
            'fell_short': len(discarded) < wanted, 'reasons_note': DISCARD_NOTE}


def page_hidden(tabs):
    """True when no loaded tab outside the discards page is visible (a locked screen occludes every window)."""
    loaded = [t for t in tabs if not t['discards_page'] and t['state'] != 'discarded']
    if not loaded:
        return None
    return not any(t['visibility'] == 'visible' for t in loaded)


def _pid(value):
    return value.get('pid') if isinstance(value, dict) else value


BENCH_TITLE = re.compile(r'^Bench page \d+$')  # tests/fixtures/bench-pages: <title>Bench page N</title>
SERVICE_NAME = re.compile(r'^[a-z_]+(\.[a-z_]+)*\.mojom\.[A-Za-z]+$')


def bench_title_hosts(infos):
    """Bench page title -> its benchN.test host, from getTabDiscardsInfo (kept only while unambiguous; never stored)."""
    hosts = collections.defaultdict(set)
    for info in infos or []:
        url, title = info.get('tabUrl') or '', info.get('title') or ''
        if is_bench_url(url) and BENCH_TITLE.match(title):
            hosts[title].add(urllib.parse.urlsplit(url).hostname)
    return {title: next(iter(found)) for title, found in hosts.items() if len(found) == 1}


def main_frame_items(description):
    """The main frames a renderer's description lists: discards_ui.cc joins their titles (or URLs) with ', ' before any
    '; ' that starts subframes and workers. An inactive frame (BFCache:, Prerender:, Inactive:) is not a live tab."""
    first = (description or '').split('; ')[0]
    if not first or first == 'Renderer' or first.startswith(('Subframe: ', 'Service Worker', 'Shared Worker',
                                                             'Dedicated Worker')):
        return []
    return first.split(', ')


def bench_frames(description, title_hosts=None):
    """(how many benchmark pages a renderer hosts as live main frames, their exact benchN.test hosts where known)."""
    count, hosts = 0, set()
    for item in main_frame_items(description):
        if BENCH_TITLE.match(item):
            count += 1
            if (title_hosts or {}).get(item):
                hosts.add(title_hosts[item])
        elif is_bench_url(item):
            count += 1
            hosts.add(urllib.parse.urlsplit(item).hostname)
    return count, sorted(hosts)


def parse_memory_dumps(dumps, title_hosts=None):
    """getProcessMemoryDumps -> per process: role, numbers, and benchmark hosts. No description is ever stored: for a
    renderer it is a tab title or a URL. Processes are numbered, not identified by pid."""
    if not dumps:
        return None
    descriptions = {_pid(d.get('pid')): d.get('description') or '' for d in dumps.get('processDescriptions') or []}
    processes = []
    for index, dump in enumerate(dumps.get('processDumps') or []):
        kind = PROCESS_TYPES.get(dump.get('processType'), 'other')
        description = descriptions.get(_pid(dump.get('pid')), '')
        count, hosts = bench_frames(description, title_hosts) if kind == 'renderer' else (0, [])
        if kind != 'renderer':
            role = kind
        elif count:
            role = 'renderer: benchmark page'
        elif description == 'Renderer':
            role = 'renderer: no page (the spare)'
        else:
            role = 'renderer: other content'
        service = dump.get('serviceName')
        os_dump = dump.get('osDump') or {}
        allocators = {}
        for name, allocator in sorted((dump.get('chromeAllocatorDumps') or {}).items()):
            entries = (allocator or {}).get('numericEntries') or {}
            size = entries.get('effective_size', entries.get('size'))
            if size is not None:
                allocators[name] = round(size / 1024)
        processes.append({'index': index, 'type': kind, 'role': role,
                          'service': service if isinstance(service, str) and SERVICE_NAME.match(service) else None,
                          'bench_main_frames': count, 'bench_hosts': hosts,
                          'private_footprint_kib': os_dump.get('privateFootprintKb'),
                          'resident_kib': os_dump.get('residentSetKb'),
                          'shared_footprint_kib': os_dump.get('sharedFootprintKb'), 'allocators_kib': allocators})
    total = sum(p['private_footprint_kib'] or 0 for p in processes)
    return {'success': bool(dumps.get('success')), 'processes': processes, 'private_footprint_mib': round(total / 1024, 1)}


STRONG_CHECK = 'chromium main frames: one benchmark page per renderer'
WEAK_CHECK = 'process count (weaker: two benchmark tabs sharing one renderer would pass)'


NOT_A_RENDERER = re.compile(r'^(Browser|GPU Process|Utility( \(.*\))?|Zygote|Sandbox Helper|Other Process)$')


def described_frames(dumps, title_hosts=None):
    """processDescriptions (the complete list of processes) -> the benchmark main frames of each renderer it describes.
    A pid that processDumps types decides; otherwise the description's own form does (discards_ui.cc)."""
    kinds = {_pid(d.get('pid')): PROCESS_TYPES.get(d.get('processType'), 'other') for d in dumps.get('processDumps') or []}
    frames = []
    for item in dumps.get('processDescriptions') or []:
        description = item.get('description') or ''
        kind = kinds.get(_pid(item.get('pid')))
        if kind is None:
            kind = 'other' if NOT_A_RENDERER.match(description) else 'renderer'
        if kind == 'renderer':
            frames.append(bench_frames(description, title_hosts)[0])
    return frames


def strong_check_problem(dumps, frames):
    """Why the strong check cannot be trusted with these dumps, or None."""
    if not dumps.get('success'):
        return "Chromium says its memory dumps were incomplete (success is false)"
    if not frames:
        return 'no renderer has a description'
    return None


def renderer_sharing_check(frames, tabs):
    """The strong check: every live benchmark tab is a main frame in some renderer, and no renderer hosts two."""
    live = sum(1 for t in tabs if t['bench'] and t['state'] != 'discarded')
    total, shared = sum(frames), sum(1 for count in frames if count > 1)
    return {'method': STRONG_CHECK, 'renderers': len(frames),
            'renderers_with_bench_pages': sum(1 for count in frames if count),
            'bench_main_frames': total, 'live_bench_tabs': live, 'shared_renderers': shared,
            'ok': shared == 0 and total == live}


DISCARDS_READY = "location.href + ' ' + document.readyState"


def open_discards_window(session, main_target=None, timeout=30.0, wait=8.0):
    """chrome://discards in a second window: in the background first; if it stays on about:blank, navigate it there; if
    that fails too, a window in front. Returns (target, page session, how, whether it is really another window)."""
    attempts = []
    for background in (True, False):
        how = 'background window' if background else 'window in front'
        target = session.call('Target.createTarget', {'url': DISCARDS_URL, 'newWindow': True,
                                                      'background': background})['targetId']
        last = {}

        def ready():
            last['href'] = session.evaluate(DISCARDS_READY, page, timeout) or ''
            return last['href'].startswith('chrome://discards') and last['href'].endswith(' complete')
        try:
            page = session.call('Target.attachToTarget', {'targetId': target, 'flatten': True})['sessionId']
            loaded = wait_for(ready, wait, step=0.1)[1]
            if not loaded:
                session.call('Page.navigate', {'url': DISCARDS_URL}, page, timeout)
                loaded = wait_for(ready, wait, step=0.1)[1]
                how += ', navigated'
            if loaded:
                separate = None
                if main_target:
                    try:
                        separate = (session.call('Browser.getWindowForTarget', {'targetId': target})['windowId'] !=
                                    session.call('Browser.getWindowForTarget', {'targetId': main_target})['windowId'])
                    except DevToolsError:
                        pass
                return target, page, how, separate
        except DevToolsError as error:
            last['error'] = str(error)[:120]
        attempts.append(f"{how}: stayed at {public_url((last.get('href') or '').split(' ')[0]) or 'nothing'}"
                        + (f" ({last['error']})" if last.get('error') else ''))
        close_target(session, target)
    raise DevToolsError('chrome://discards did not load: ' + '; '.join(attempts))


def close_target(session, target):
    try:
        session.call('Target.closeTarget', {'targetId': target}, timeout=10)
    except (DevToolsError, OSError):
        pass


def visit_discards(session, discard_urls=None, reason='proactive', choose=None, dumps=True, timeout=30.0,
                   main_target=None):
    """Open chrome://discards in a second window, run the script there, and close the window.

    With `choose` (tabs -> URLs), the tabs are read first and the chosen ones discarded in the same window. The result
    holds raw titles for apply_discards_visit to use; it is never stored as it is."""
    target, page, how, separate = open_discards_window(session, main_target, timeout)
    try:
        first = json.loads(session.evaluate(discards_script(None, reason, dumps), page, timeout))
        first['window'] = {'how': how, 'separate_window': separate}
        if choose is not None:
            discard_urls = choose(parse_tabs(first.get('tabs')))
        if discard_urls:
            second = json.loads(session.evaluate(discards_script(discard_urls, reason, False), page, timeout))
            first['tabs_after'] = second.get('tabs_after') or second.get('tabs')
            first['errors'] = (first.get('errors') or []) + (second.get('errors') or [])
        first['discard_urls'] = list(discard_urls or [])
        return first
    finally:
        close_target(session, target)


def apply_discards_visit(state, visit):
    """Chromium's dumps, the renderer check they allow, the tab visibility and the discards page's own view, onto a
    memory state. Only parsed values are kept: no title, no description, no URL but benchN.test and browser pages."""
    raw_tabs = visit.get('tabs')
    tabs = parse_tabs(raw_tabs)
    dumps, title_hosts = visit.get('dumps'), bench_title_hosts(raw_tabs)
    chromium = parse_memory_dumps(dumps, title_hosts)
    state['chromium'] = chromium
    state['chromium_note'] = 'read with the chrome://discards window open: its renderer is among the processes'
    state['page_hidden'] = page_hidden(tabs)
    state['tab_states'] = dict(collections.Counter(t['state'] for t in tabs if not t['discards_page']))
    state['discards_page'] = {'visibility_state': visit.get('visibility_state'),
                              'device_pixel_ratio': visit.get('device_pixel_ratio'), 'window': visit.get('window'),
                              'errors': [public_page_error(e) for e in visit.get('errors') or []]}
    if dumps:
        frames = described_frames(dumps, title_hosts)
        problem = strong_check_problem(dumps, frames)
        if problem is None:
            state['renderer_check'] = renderer_sharing_check(frames, tabs)
        else:  # the weaker check stands, and says why
            state['renderer_check'] = dict(state['renderer_check'], note=f'the strong check was not used: {problem}')


PAGE_ERROR = re.compile(r'^(own remote|page remote|dumps): [A-Za-z]+$|^getProcessMemoryDumps is not in this build$')


def public_page_error(text):
    """The discards script reports error names only; anything else is left out."""
    return text if isinstance(text, str) and PAGE_ERROR.match(text) else 'an error whose text is left out'




# ----------------------------------------------------------------------------------------------------------------------
# Memory states


def read_processes(host, root_pid, seen):
    """Every process in the tree this tool started, with its footprint. `seen` keeps each pid's start time. If the root
    pid now belongs to another process (its start time differs from the one recorded), nothing is read: its children
    are a stranger's."""
    if root_pid in seen and not alive(host, root_pid, seen[root_pid]):
        return []
    table = parse_ps(host.ps())
    processes = []
    for pid in tree_of(table, root_pid):
        _, rss, command = table[pid]
        entry = {'pid': pid, 'type': classify(command, pid == root_pid), 'rss_kib': rss}
        usage = host.rusage(pid)
        if 'error' in usage:
            entry['error'] = usage['error']
        else:
            entry['footprint_kib'] = usage['phys_footprint'] // 1024
            entry['lifetime_max_footprint_kib'] = usage['lifetime_max_phys_footprint'] // 1024
            seen.setdefault(pid, usage['proc_start_abstime'])
        processes.append(entry)
    return processes


# Contents outside tabs that run in a renderer process (not an extension process): browser_ui is top-chrome WebUI.
# Extension background pages and chrome-extension:// pages run in processes classified `extension`, so they are left out.
OTHER_CONTENTS_TYPES = ('browser_ui', 'other', 'webview')


def _in_extension_process(target):
    return urllib.parse.urlsplit(target.get('url') or '').scheme == 'chrome-extension'


def target_census(targets, discarded=()):
    """/json/list (read over HTTP: nothing attaches) -> the live tabs, and contents outside tabs with their own renderer."""
    pages = [t for t in targets if t.get('type') == 'page' and not (t.get('url') or '').startswith(DISCARDS_URL)
             and t.get('url') not in discarded and not _in_extension_process(t)]
    others = [t for t in targets if t.get('type') in OTHER_CONTENTS_TYPES and not _in_extension_process(t)]
    return {'live_tabs': len(pages), 'other_contents': sorted(public_url(t.get('url')) for t in others),
            'target_types': dict(sorted(collections.Counter(t.get('type') or '?' for t in targets).items()))}


def renderer_check(processes, live_tabs, other_contents=0):
    """The weaker fallback: renderers = live tabs + other contents + the spare (0 or 1). It cannot see two tabs sharing a
    renderer, which renderer_sharing_check can when Chromium's dumps are available."""
    renderers = sum(1 for p in processes if p['type'] == 'renderer')
    if live_tabs is None:
        return {'method': WEAK_CHECK, 'renderers': renderers, 'live_tabs': None, 'other_contents': None, 'spare': None,
                'ok': None}
    spare = renderers - live_tabs - other_contents
    return {'method': WEAK_CHECK, 'renderers': renderers, 'live_tabs': live_tabs, 'other_contents': other_contents,
            'spare': spare, 'ok': 0 <= spare <= 1}


def _median(values):
    return statistics.median(values) if values else None


LIFETIME_NOTE = 'sum of per-process lifetime peaks (peaks taken at different times), not a peak of the total'


def summarize_state(readings, census=None):
    """Samples of read_processes -> one memory state (medians across samples; per process from the last one)."""
    last = readings[-1] if readings else []
    census = census or {'live_tabs': None, 'other_contents': [], 'target_types': {}}
    live_tabs = census['live_tabs']

    def total(processes, key, kinds=None):
        return sum(p[key] for p in processes if key in p and (kinds is None or p['type'] in kinds))
    footprints = [round(total(r, 'footprint_kib') / 1024, 1) for r in readings]
    by_type = {}
    for kind in sorted({p['type'] for r in readings for p in r}):
        by_type[kind] = {'processes': sum(1 for p in last if p['type'] == kind),
                         'footprint_mib': round(_median([total(r, 'footprint_kib', {kind}) for r in readings]) / 1024, 1),
                         'rss_mib': round(_median([total(r, 'rss_kib', {kind}) for r in readings]) / 1024, 1)}
    readable = [p for p in last if 'error' not in p]
    return {
        'processes': len(last),
        'rss_mib': round(_median([total(r, 'rss_kib') for r in readings] or [0]) / 1024, 1),
        'footprint_mib': round(_median(footprints), 1) if readable else None,
        'lifetime_max_footprint_mib': round(total(last, 'lifetime_max_footprint_kib') / 1024, 1) if readable else None,
        'lifetime_max_footprint_note': LIFETIME_NOTE,
        'samples_footprint_mib': footprints,
        'by_type': by_type,
        'per_process': [{k: p[k] for k in ('pid', 'type', 'footprint_kib', 'lifetime_max_footprint_kib', 'rss_kib')}
                        for p in readable],
        'unreadable': [{'pid': p['pid'], 'type': p['type'], 'error': p['error']} for p in last if 'error' in p],
        'dedup_total_mib': None,
        'live_tabs': live_tabs,
        'other_contents': census['other_contents'],
        'target_types': census['target_types'],
        'renderer_check': renderer_check(last, live_tabs, len(census['other_contents'])),
        'machine_memory': None,
        'page_hidden': None,
        'chromium': None,
    }


def dedup_total(result, pids):
    """footprint -j's total, only when it covered exactly these pids without errors: never a partial total."""
    if result.get('error'):
        return None, result['error']
    if result.get('errors'):
        return None, f"footprint reported {result['errors']} errors, so its total is left out"
    asked, covered = set(pids), set(result.get('per_pid_kib') or {})
    if covered != asked:
        return None, (f'footprint covered {len(covered & asked)} of the {len(asked)} processes asked for '
                      f'({len(covered - asked)} others), so its total is left out')
    return result.get('total_mib'), None


def measure_state(host, root_pid, options, seen, census, scratch, sleep=time.sleep):
    """Settle, sample, de-duplicate, and record the machine's memory before and after."""
    before = read_memory_state(host)
    sleep(options.settle)
    readings = []
    for index in range(max(1, options.samples)):
        if index:
            sleep(options.sample_interval)
        readings.append(read_processes(host, root_pid, seen))
    state = summarize_state(readings, census())
    if options.dedup:
        pids = [p['pid'] for p in readings[-1]]
        state['dedup_total_mib'], note = dedup_total(host.footprint_total(pids, scratch), pids)
        if note:
            state['dedup_note'] = note
    state['machine_memory'] = {'before': before, 'after': read_memory_state(host)}
    state['settle_s'] = options.settle
    state['chromium_note'] = 'not read in this state: DevTools attaches only after every tab is open'
    return state


# ----------------------------------------------------------------------------------------------------------------------
# One run

DEBUG_PAGES_PREF = 'internal_only_uis_enabled'  # components/webui/chrome_urls/pref_names.h
SINGLETON_PREFIX = 'Singleton'  # SingletonLock, SingletonSocket, SingletonCookie: links to a live browser


class TemplateError(ValueError):
    pass


def template_problems(template):
    """Symlinks and special files anywhere in the template, other than Chromium's Singleton* (never copied)."""
    problems = []
    for folder, dirs, files in os.walk(template, followlinks=False):
        for name in dirs + files:
            if name.startswith(SINGLETON_PREFIX):
                continue
            path = os.path.join(folder, name)
            relative = os.path.relpath(path, template)
            if os.path.islink(path):
                problems.append(f'{relative} (a link)')
            elif not os.path.isdir(path) and not os.path.isfile(path):
                problems.append(f'{relative} (not a regular file)')
        dirs[:] = [d for d in dirs if not d.startswith(SINGLETON_PREFIX) and not os.path.islink(os.path.join(folder, d))]
    return sorted(problems)


def check_template(template):
    problems = template_problems(template)
    if problems:
        shown = ', '.join(problems[:5]) + (f' and {len(problems) - 5} more' if len(problems) > 5 else '')
        raise TemplateError(f'The profile template holds {shown}. A copy could reach outside itself (a live browser or '
                            f'another folder), so nothing was launched: use a template without links.')


def copy_template(template, profile):
    """A copy of the template without Singleton*, refusing any other link or special file (checked before and after)."""
    check_template(template)
    shutil.copytree(template, profile, symlinks=True,
                    ignore=lambda folder, names: [n for n in names if n.startswith(SINGLETON_PREFIX)])
    problems = template_problems(profile)
    if problems:
        raise TemplateError(f'The copy of the template holds {", ".join(problems[:5])}: nothing was launched.')


def has_link_component(path, root):
    """True when any component of `path` below `root` is a symlink."""
    current = Path(root)
    for part in Path(path).relative_to(root).parts:
        current = current / part
        if current.is_symlink():
            return True
    return False


def within(path, root):
    real, base = os.path.realpath(path), os.path.realpath(root)
    return os.path.commonpath([real, base]) == base


def remove_sessions(profile):
    """Delete the copy's saved sessions (start from one window), only through paths that stay inside the copy."""
    profile = Path(profile)
    removed = []
    for folder in sorted(list(profile.glob('Default/Sessions')) + list(profile.glob('Profile */Sessions'))):
        if has_link_component(folder, profile) or not within(folder, profile):
            raise TemplateError(f'{folder.relative_to(profile)} goes through a link: not removed, nothing launched')
        shutil.rmtree(folder)
        removed.append(str(folder.relative_to(profile)))
    return removed


def enable_debug_pages(profile):
    """chrome://discards is an internal debugging page, which Chromium sends to chrome://debug-webuis-disabled unless Local
    State turns them on (no switch does). Set that in this run's own copy; a symlink is replaced, never written through,
    so the template stays untouched."""
    path = Path(profile) / 'Local State'
    try:
        state = json.loads(path.read_text()) if path.exists() else {}
    except (OSError, ValueError):
        state = {}
    if not isinstance(state, dict):
        state = {}
    state[DEBUG_PAGES_PREF] = True
    if path.is_symlink():
        path.unlink()
    path.write_text(json.dumps(state))


def browser_flags(profile, port, options):
    return [f'--user-data-dir={profile}', '--use-mock-keychain', '--no-first-run', '--no-default-browser-check',
            '--disable-breakpad', f'--remote-debugging-port={port}',
            f'--host-resolver-rules={host_resolver_rules(options.allow_network)}',
            f'--window-size={WINDOW[0]},{WINDOW[1]}', '--window-position=0,0', *options.flag]


def new_run(method):
    run = {key: None for key in RUN_KEYS}
    run.update({'launch': {'method': method, 'launch_to_process_create_ms': None}, 'conditions': {}, 'valid': False,
                'conditions_checked': True, 'invalid_reasons': [], 'unverified': [], 'pages_served': {},
                'leftover_helpers_stopped': 0})
    return run


def find_launched(table, profile, host=None, not_before=None):
    """The browser `open` started: this run's own --user-data-dir and no --type, whatever its argv[0] (App Translocation
    runs a quarantined app from another path), started no earlier than the launch. Never matched by name."""
    token = f' --user-data-dir={profile} '
    found = []
    for pid, (_, _, command) in table.items():
        if token not in f' {command} ' or any(t.startswith('--type=') for t in command.split()):
            continue
        if host is not None and not_before is not None:
            usage = host.rusage(pid)
            if 'error' in usage or usage.get('proc_start_abstime', -1) < not_before:
                continue
        found.append(pid)
    return min(found) if found else None


def alive(host, pid, start):
    """Still the same process: same pid and the same start time, not exited. Never a name."""
    usage = host.rusage(pid)
    if 'error' in usage or usage.get('proc_exit_abstime'):
        return False
    return start is None or usage.get('proc_start_abstime') == start


STOP_TIMEOUT_S = 20.0
HELPER_WAIT_S = 10.0
FIND_TIMEOUT_S = 15.0


def stop_browser(host, process, root, seen, close_over_devtools=None, endpoint_answers=None):
    """Stop exactly what this run started: the exec'd process, else the pid found by its user-data folder, else (pid never
    found) Browser.close over the endpoint that answered. Then the helpers it left, by exact pid and start time.

    Returns {how, leftover_helpers_stopped, browser_may_still_run}; the last is true while the endpoint still answers."""
    how = 'nothing to stop'
    if process is not None:
        how = 'SIGTERM to the process this run started'
        process.terminate()
        try:
            process.wait(timeout=STOP_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)
            how += ', then SIGKILL'
    elif root is not None:
        how = 'SIGTERM to the browser found by its user-data folder'
        if alive(host, root, seen.get(root)):
            os.kill(root, signal.SIGTERM)
            _, gone = wait_for(lambda: not alive(host, root, seen.get(root)), STOP_TIMEOUT_S, step=0.1)
            if not gone and alive(host, root, seen.get(root)):
                os.kill(root, signal.SIGKILL)
                how += ', then SIGKILL'
    elif close_over_devtools is not None:
        how = 'Browser.close over the debugging endpoint (the pid was never found)'
        try:
            close_over_devtools()
        except (DevToolsError, OSError, ValueError):
            pass  # the browser drops the connection as it quits
        if endpoint_answers is not None:
            wait_for(lambda: not endpoint_answers(), STOP_TIMEOUT_S, step=0.2)
    wait_for(lambda: not any(alive(host, pid, start) for pid, start in seen.items() if pid != root), HELPER_WAIT_S,
             step=0.2)
    leftovers = [pid for pid, start in seen.items() if pid != root and alive(host, pid, start)]
    for pid in leftovers:
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
    still = bool(endpoint_answers()) if endpoint_answers is not None else False
    if process is None and root is not None and alive(host, root, seen.get(root)):
        still = True
    return {'how': how, 'leftover_helpers_stopped': len(leftovers), 'browser_may_still_run': still}


def endpoint_answers(port):
    try:
        cdp_json(port, '/json/version')
        return True
    except Exception:
        return False


def close_browser_over_devtools(ws_url):
    session = DevToolsSession(ws_url, timeout=5)
    try:
        session.call('Browser.close', timeout=5)
    finally:
        session.sock.close()


def launch_exec(executable, flags):
    return subprocess.Popen([str(executable), *flags], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def launch_open(app, flags):
    subprocess.run(['open', '-n', str(Path(app).resolve()), '--args', *flags], stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=60, check=True)


class RunError(RuntimeError):
    """A failure whose message this file wrote (fixed text, no paths): the only message that reaches the report."""


def public_failure(error, stage):
    """What the report says about a failure: its type and the step, never its text (it can hold paths and hosts)."""
    if isinstance(error, RunError):
        return f'{error} (while {stage})'
    return f'{type(error).__name__} while {stage} (the details are on stderr)'


def report_failure(error, stage):
    print(f'run failed while {stage}: {type(error).__name__}: {error}', file=sys.stderr)
    return public_failure(error, stage)


def ms_since(started):
    return round(1000 * (time.monotonic() - started), 1)


def run_once(app, executable, template, options, host):
    """One launch, measured. Everything it creates (the temporary folder, the page server, the browser) is inside the
    try, so the finally cleans up whatever got started, and an exception marks the run instead of dropping it."""
    run = new_run(options.launch)
    hosts = [site_host(i) for i in range(options.tabs)]
    scratch = server = session = process = root = ws_url = profile = port = None
    seen, launched, abs_started, stage = {}, False, None, 'preparing the run'
    try:
        scratch = Path(tempfile.mkdtemp(prefix='crescent-bench-'))
        server = PageServer(expected_hosts=hosts)
        port = free_port()
        profile = scratch / 'user-data'
        stage = 'copying the profile template'
        copy_template(template, profile)
        stage = "removing the copy's saved sessions"
        remove_sessions(profile)
        if options.discards_page or options.discard:
            enable_debug_pages(profile)
        stage = 'reading the conditions'
        run['conditions']['before'] = read_conditions(host)
        flags = browser_flags(profile, port, options)
        stage = 'launching the browser'
        started, abs_started = time.monotonic(), host.abs_now()
        if options.launch == 'exec':
            process = launch_exec(executable, flags)
            root = process.pid
            launched = True
        else:
            launched = True  # from the call on: open can fail or time out after the app has started
            launch_open(app, flags)
        stage = 'waiting for the debugging endpoint'
        endpoint_elapsed, endpoint = wait_for(lambda: cdp_json(port, '/json/version'), 60, step=0.005)
        run['debug_endpoint_ms'] = None if endpoint_elapsed is None else ms_since(started)
        ws_url = (endpoint or {}).get('webSocketDebuggerUrl')
        if root is None:
            root = wait_for(lambda: find_launched(parse_ps(host.ps()), profile, host, abs_started), FIND_TIMEOUT_S,
                            step=0.05)[1]
            if root is None:
                raise RunError('the browser open started was not found by its own user-data folder')
        usage = host.rusage(root)
        if 'proc_start_abstime' in usage:
            seen[root] = usage['proc_start_abstime']
            run['launch']['launch_to_process_create_ms'] = round(
                host.abs_to_ms(usage['proc_start_abstime'] - abs_started), 1)
        if endpoint is None:
            raise RunError('the debugging endpoint did not answer within 60 s')
        stage = 'waiting for the first page'
        first, _ = wait_for(lambda: page_targets(port), 60)
        run['first_page_target_ms'] = None if first is None else ms_since(started)

        def live_tabs(discarded=()):
            return lambda: target_census(cdp_json(port, '/json/list'), discarded)
        stage = 'measuring the first window'
        run['memory_first_window'] = measure_state(host, root, options, seen, live_tabs(), scratch)
        stage = 'opening the tabs'
        load_times = []
        for index in range(options.tabs):
            opened = time.monotonic()
            cdp_open(port, site_url(index, server.port))
            load_times.append(ms_since(opened))
        run['tab_open_ms_median'] = round(statistics.median(load_times), 1) if load_times else None
        last_state = 'memory_first_window'
        stage = 'measuring with the tabs open'
        if options.tabs:
            run['memory_with_tabs'] = dict(measure_state(host, root, options, seen, live_tabs(), scratch),
                                           tabs=options.tabs)
            last_state = 'memory_with_tabs'
        # DevTools attaches only now, after every tab is open (attaching changes process sharing). This browser-level
        # session stays open to the end, so the after-discard state carries a little DevTools overhead.
        wait = HISTOGRAM_WAIT_S - (time.monotonic() - started)
        if wait > 0:
            time.sleep(wait)
        stage = 'reading the startup histograms'
        session = DevToolsSession(ws_url)
        histograms = session.call('Browser.getHistograms', {'query': 'Startup.'}).get('histograms')
        run['startup_histograms'] = dict(read_at_ms=ms_since(started), **parse_histograms(histograms))
        discarded, main = [], None
        stage = 'reading and discarding through chrome://discards'
        if options.discards_page or options.discard:
            choose = (lambda tabs: choose_discards(tabs, options.discard)) if options.discard else None
            main = next((t['id'] for t in page_targets(port) if not (t.get('url') or '').startswith(DISCARDS_URL)), None)
            try:
                visit = visit_discards(session, reason=options.reason, choose=choose, main_target=main)
            except DevToolsError as error:
                if options.discard:
                    raise  # discards were asked for: the run failed
                report_failure(error, stage)  # only Chromium's view is missing: the text goes to stderr
                run[last_state]['discards_page'] = {'errors': ['chrome://discards could not be read (the details are '
                                                               'on stderr)']}
                visit = None
            if visit is not None:
                apply_discards_visit(run[last_state], visit)
            if visit is not None and options.discard:
                requested = visit['discard_urls']
                after = parse_tabs(visit.get('tabs_after') or visit.get('tabs'))
                run['discard'] = summarize_discards(options.discard, requested, after, options.reason)
                discarded = [t['url'] for t in after if t['state'] == 'discarded']
        stage = 'measuring after the discards'
        if options.discard:
            run['memory_after_discard'] = measure_state(host, root, options, seen, live_tabs(set(discarded)), scratch)
            if options.discards_page:
                apply_discards_visit(run['memory_after_discard'],
                                     visit_discards(session, reason=options.reason, main_target=main))
    except Exception as error:  # the run is kept and marked, never dropped
        run['error'] = report_failure(error, stage)
    finally:
        if server is not None:
            run['pages_served'] = {host_name: server.served.get(host_name, 0) for host_name in hosts}
        if session is not None:
            session.close()
        stop = {'how': 'nothing was launched', 'leftover_helpers_stopped': 0, 'browser_may_still_run': False}
        if launched:
            if root is None and options.launch == 'open':  # it may have started late
                root = find_launched(parse_ps(host.ps()), profile, host, abs_started)
                if root is not None:
                    seen.setdefault(root, host.rusage(root).get('proc_start_abstime'))
            close = (lambda: close_browser_over_devtools(ws_url)) if ws_url else None
            try:
                stop = stop_browser(host, process, root, seen, close, lambda: endpoint_answers(port))
            except OSError as error:
                run['error'] = run['error'] or report_failure(error, 'stopping the browser')
                stop['browser_may_still_run'] = True
            if options.launch == 'open' and root is None and ws_url is None:
                stop['browser_may_still_run'] = True
                stop['note'] = ('open may have started a browser that this run never found by its user-data folder and '
                                'whose debugging endpoint never answered')
            elif stop['browser_may_still_run']:
                stop['note'] = f'the debugging endpoint on port {port} still answers after stopping'
        run['stop'] = stop
        run['leftover_helpers_stopped'] = stop['leftover_helpers_stopped']
        if server is not None:
            server.close()
        run['conditions']['after'] = read_conditions(host)
        if scratch is not None:
            if stop['browser_may_still_run']:
                print(f"WARNING: a browser this run started may still be running ({stop.get('note')}). Its temporary "
                      f'folder was kept: {scratch}', file=sys.stderr)
            else:
                shutil.rmtree(scratch, ignore_errors=True)
    return run


# ----------------------------------------------------------------------------------------------------------------------
# Statistics


def quantile(sorted_values, q):
    """Linear interpolation between closest ranks (the 'inclusive' method)."""
    if not sorted_values:
        return None
    position = q * (len(sorted_values) - 1)
    low = int(position)
    high = min(low + 1, len(sorted_values) - 1)
    return sorted_values[low] + (sorted_values[high] - sorted_values[low]) * (position - low)


def mad(values):
    """Median absolute deviation, unscaled (not multiplied by 1.4826): the plan's '3 x MAD' read literally."""
    if not values:
        return None
    centre = statistics.median(values)
    return statistics.median([abs(v - centre) for v in values])


def resample(values, rng):
    """A bootstrap resample. Only rng.random() is used: Python keeps its sequence stable for a given integer seed."""
    n = len(values)
    return [values[int(rng.random() * n)] for _ in range(n)]


def bootstrap_median_ci(values, seed=0, resamples=2000, level=0.95):
    if not values:
        return None
    rng = random.Random(seed)
    medians = sorted(statistics.median(resample(values, rng)) for _ in range(resamples))
    tail = (1 - level) / 2
    return [round(quantile(medians, tail), 3), round(quantile(medians, 1 - tail), 3)]


def bootstrap_difference_ci(a, b, seed=0, resamples=2000, level=0.95):
    if not a or not b:
        return None
    rng = random.Random(seed)
    differences = sorted(statistics.median(resample(b, rng)) - statistics.median(resample(a, rng))
                         for _ in range(resamples))
    tail = (1 - level) / 2
    return [round(quantile(differences, tail), 3), round(quantile(differences, 1 - tail), 3)]


def summarize(values, seed=0, resamples=2000, first_run=None, without_first=None):
    if not values:
        return {'n': 0, 'median': None, 'q1': None, 'q3': None, 'iqr': None, 'min': None, 'max': None, 'mad': None,
                'ci95': None, 'first_run': first_run, 'median_without_first_run': None}
    ordered = sorted(values)
    q1, q3 = quantile(ordered, 0.25), quantile(ordered, 0.75)
    return {'n': len(values), 'median': round(statistics.median(values), 3), 'q1': round(q1, 3), 'q3': round(q3, 3),
            'iqr': round(q3 - q1, 3), 'min': ordered[0], 'max': ordered[-1], 'mad': round(mad(values), 3),
            'ci95': bootstrap_median_ci(values, seed, resamples), 'first_run': first_run,
            'median_without_first_run': round(statistics.median(without_first), 3) if without_first else None}


VERDICT_WORDS = ('real', 'real (zero spread)', 'within noise', 'no difference')  # and 'not judged: <why>'
UNCHECKED_NOTE = ('includes runs from a schema 1 report, whose conditions were never checked (the memory plan says those '
                  'were probably taken with the screen locked)')


def compare(a, b, seed=0, resamples=2000, unchecked=(0, 0)):
    """B against A. Real only when |median B - median A| > max(5% of median A, 3 x the larger MAD), MAD unscaled.

    Equal medians are 'no difference'; a difference with zero spread on both sides that passes is 'real (zero spread)'.
    A side made only of unchecked (schema 1) runs is never the basis of a verdict."""
    base = {'n_a': len(a), 'n_b': len(b), 'unchecked_a': unchecked[0], 'unchecked_b': unchecked[1]}
    if len(a) < 2 or len(b) < 2:
        return dict(base, median_a=_median(a), median_b=_median(b), difference=None, difference_pct=None, threshold=None,
                    real=None, verdict='not judged: fewer than 2 valid runs on one side', ci95_difference=None,
                    enough_runs=False)
    median_a, median_b = statistics.median(a), statistics.median(b)
    mad_a, mad_b = mad(a), mad(b)
    threshold = max(0.05 * abs(median_a), 3 * max(mad_a, mad_b))
    difference = median_b - median_a
    real_word, zero_spread_word, noise_word, same_word = VERDICT_WORDS
    if difference == 0:
        real, verdict = False, same_word
    elif abs(difference) > threshold:
        real, verdict = True, zero_spread_word if mad_a == 0 and mad_b == 0 else real_word
    else:
        real, verdict = False, noise_word
    result = dict(base, median_a=round(median_a, 3), median_b=round(median_b, 3), difference=round(difference, 3),
                  difference_pct=round(100 * difference / median_a, 2) if median_a else None,
                  threshold=round(threshold, 3), real=real, verdict=verdict,
                  ci95_difference=bootstrap_difference_ci(a, b, seed, resamples),
                  enough_runs=min(len(a), len(b)) >= PLAN_COMPARE_RUNS)
    if unchecked[0] >= len(a) or unchecked[1] >= len(b):
        result.update(real=None, verdict='not judged: one side has only unchecked runs', note=UNCHECKED_NOTE)
    elif unchecked[0] or unchecked[1]:
        result['note'] = UNCHECKED_NOTE
    return result


def alternate(apps, runs_per_app):
    """A B A B ...: each app's nth run sits next to the other's, so drift over the session hits both alike."""
    return [app for _ in range(runs_per_app) for app in apps]


def metric_paths():
    paths = [('debug_endpoint_ms', ('debug_endpoint_ms',)),
             ('first_page_target_ms', ('first_page_target_ms',)),
             ('launch_to_process_create_ms', ('launch', 'launch_to_process_create_ms')),
             (PROCESS_CREATE_TO_APPLICATION_START, ('startup_histograms', 'process_create_to_application_start_ms'))]
    for name in FROM_APPLICATION_START:
        paths.append((f'{name}.from_process_create_ms', ('startup_histograms', 'histograms', name,
                                                         'from_process_create_ms')))
    for name in ('Startup.CreateFirstProfile', 'Startup.BrowserMessageLoopStartHardFaultCount',
                 'Startup.BrowserWindowFirstPaintHardFaultCount'):
        paths.append((name, ('startup_histograms', 'histograms', name, 'value')))
    paths.append(('tab_open_ms_median', ('tab_open_ms_median',)))
    for state in STATES:
        for key in ('footprint_mib', 'dedup_total_mib', 'rss_mib', 'lifetime_max_footprint_mib'):
            paths.append((f'{state}.{key}', (state, key)))
        paths.append((f'{state}.chromium_private_footprint_mib', (state, 'chromium', 'private_footprint_mib')))
    return paths


def get_path(data, path):
    for key in path:
        if not isinstance(data, dict):
            return None
        data = data.get(key)
    return data if isinstance(data, (int, float)) and not isinstance(data, bool) else None


def app_stats(runs, app, label, seed=0, resamples=2000):
    mine = [r for r in runs if r['app'] == app]
    valid = [r for r in mine if r['valid']]
    first = mine[0] if mine else None
    metrics = {}
    for name, path in metric_paths():
        values = [v for v in (get_path(r, path) for r in valid) if v is not None]
        if not values:
            continue
        without_first = [v for v in (get_path(r, path) for r in valid if r is not first) if v is not None]
        metrics[name] = summarize(values, seed, resamples, first_run=get_path(first, path) if first else None,
                                  without_first=without_first)
    return {'label': label, 'runs': len(mine), 'valid_runs': len(valid),
            'unchecked_runs': sum(1 for r in mine if not r.get('conditions_checked', True)),
            'excluded': [{'order_index': r['order_index'], 'reasons': r['invalid_reasons']} for r in mine if not r['valid']],
            'metrics': metrics}


def comparison(runs, seed=0, resamples=2000):
    result = {}
    valid = [r for r in runs if r['valid']]
    for name, path in metric_paths():
        sides = {}
        for key in ('A', 'B'):
            pairs = [(get_path(r, path), r.get('conditions_checked', True)) for r in valid if r['app'] == key]
            pairs = [(value, checked) for value, checked in pairs if value is not None]
            sides[key] = ([value for value, _ in pairs], sum(1 for _, checked in pairs if not checked))
        if sides['A'][0] or sides['B'][0]:
            result[name] = compare(sides['A'][0], sides['B'][0], seed, resamples, (sides['A'][1], sides['B'][1]))
    return result


# ----------------------------------------------------------------------------------------------------------------------
# The report: its schema, the table, and main

NUMBER = (int, float)
NONE = type(None)
REPORT_KEYS = {'schema_version': int, 'tool': str, 'created': str, 'method': dict, 'machine': dict, 'apps': dict,
               'build': dict, 'size': dict, 'runs': list, 'median': dict, 'stats': dict, 'comparison': (dict, NONE),
               'not_measured': list, 'caveat': str}
RUN_KEYS = {'app': str, 'label': str, 'order_index': int, 'app_run_index': int, 'first_of_app': bool,
            'conditions_checked': bool, 'launch': dict, 'valid': bool, 'invalid_reasons': list, 'unverified': list,
            'conditions': dict, 'debug_endpoint_ms': NUMBER + (NONE,), 'first_page_target_ms': NUMBER + (NONE,),
            'startup_histograms': (dict, NONE), 'memory_first_window': (dict, NONE),
            'tab_open_ms_median': NUMBER + (NONE,), 'memory_with_tabs': (dict, NONE), 'discard': (dict, NONE),
            'memory_after_discard': (dict, NONE), 'pages_served': dict, 'leftover_helpers_stopped': int,
            'stop': (dict, NONE), 'error': (str, NONE)}
STATE_KEYS = {'processes': int, 'rss_mib': NUMBER, 'footprint_mib': NUMBER + (NONE,),
              'lifetime_max_footprint_mib': NUMBER + (NONE,), 'lifetime_max_footprint_note': str,
              'samples_footprint_mib': list, 'by_type': dict, 'per_process': list, 'unreadable': list,
              'dedup_total_mib': NUMBER + (NONE,), 'live_tabs': (int, NONE), 'other_contents': list,
              'target_types': dict, 'renderer_check': dict, 'machine_memory': (dict, NONE),
              'page_hidden': (bool, NONE), 'chromium': (dict, NONE)}
SUMMARY_KEYS = {'n': int, 'median': NUMBER + (NONE,), 'q1': NUMBER + (NONE,), 'q3': NUMBER + (NONE,),
                'iqr': NUMBER + (NONE,), 'min': NUMBER + (NONE,), 'max': NUMBER + (NONE,), 'mad': NUMBER + (NONE,),
                'ci95': (list, NONE), 'first_run': NUMBER + (NONE,), 'median_without_first_run': NUMBER + (NONE,)}
VERDICT_KEYS = {'n_a': int, 'n_b': int, 'unchecked_a': int, 'unchecked_b': int, 'median_a': NUMBER + (NONE,),
                'median_b': NUMBER + (NONE,), 'difference': NUMBER + (NONE,), 'difference_pct': NUMBER + (NONE,),
                'threshold': NUMBER + (NONE,), 'real': (bool, NONE), 'verdict': str, 'ci95_difference': (list, NONE),
                'enough_runs': bool}


def _check(data, keys, where, errors):
    if not isinstance(data, dict):
        errors.append(f'{where}: not an object')
        return
    for key, kinds in keys.items():
        if key not in data:
            errors.append(f'{where}.{key}: missing')
        elif not isinstance(data[key], kinds) or (isinstance(data[key], bool) and bool not in
                                                  (kinds if isinstance(kinds, tuple) else (kinds,))):
            errors.append(f'{where}.{key}: {type(data[key]).__name__} is not {kinds}')


def validate_report(report):
    """The schema in the module docstring, checked. Returns a list of problems (empty when the report is well formed)."""
    errors = []
    _check(report, REPORT_KEYS, 'report', errors)
    for index, run in enumerate(report.get('runs') or []):
        _check(run, RUN_KEYS, f'runs[{index}]', errors)
        for state in STATES:
            if isinstance(run, dict) and run.get(state) is not None:
                _check(run[state], STATE_KEYS, f'runs[{index}].{state}', errors)
    for app, stats in (report.get('stats') or {}).items():
        for name, summary in (stats.get('metrics') or {}).items():
            _check(summary, SUMMARY_KEYS, f'stats.{app}.{name}', errors)
    for name, verdict in (report.get('comparison') or {}).items():
        _check(verdict, VERDICT_KEYS, f'comparison.{name}', errors)
    return errors


def continuity_median(runs):
    """The old report's `median` block (app A, valid runs), with devtools_ms renamed debug_endpoint_ms."""
    valid = [r for r in runs if r['app'] == 'A' and r['valid']]

    def median(*path):
        values = [v for v in (get_path(r, path) for r in valid) if v is not None]
        return round(statistics.median(values), 1) if values else None
    return {'debug_endpoint_ms': median('debug_endpoint_ms'),
            'first_page_target_ms': median('first_page_target_ms'),
            'rss_mib_first_window': median('memory_first_window', 'rss_mib'),
            'rss_mib_with_tabs': median('memory_with_tabs', 'rss_mib'),
            'processes_with_tabs': median('memory_with_tabs', 'processes'),
            'footprint_mib_first_window': median('memory_first_window', 'footprint_mib'),
            'footprint_mib_with_tabs': median('memory_with_tabs', 'footprint_mib'),
            'footprint_mib_after_discard': median('memory_after_discard', 'footprint_mib'),
            'runs': 'valid runs of app A only'}


STATISTICS_METHOD = ('valid runs only; median, IQR (inclusive quartiles), minimum, MAD UNSCALED (the plain median absolute '
                     'deviation, not multiplied by 1.4826, because the plan says "3 x MAD"; the owner may choose a scaled '
                     'MAD later), percentile bootstrap 95% interval of the median ({resamples} resamples, seed {seed}); a '
                     'difference is real only above max(5% of median A, 3 x the larger unscaled MAD); equal medians are '
                     '"no difference", a passing difference with zero spread is "real (zero spread)"')


def switch_names(flags):
    """--flag values by switch name only: a value can be a path or a URL."""
    return [flag.split('=', 1)[0] for flag in flags]


def method_block(options, runs_per_app, compare_mode):
    return {
        'launch': options.launch,
        'order': 'ABAB' if compare_mode else 'A',
        'runs_per_app': runs_per_app,
        'settle_s': options.settle, 'samples': options.samples, 'sample_interval_s': options.sample_interval,
        'tabs': options.tabs, 'discard': options.discard, 'discard_reason': options.reason,
        'host_resolver_rules': host_resolver_rules(options.allow_network),
        'window': f'{WINDOW[0]}x{WINDOW[1]}',
        'flags': ['--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-breakpad',
                  '--remote-debugging-port', '--host-resolver-rules', '--window-size', '--window-position',
                  *switch_names(options.flag)],
        'histogram_query': 'Startup.',
        'memory_metric': ('sum of ri_phys_footprint over the started process tree (the gate); RSS for continuity; '
                          f'lifetime_max_footprint_mib is the {LIFETIME_NOTE}'),
        'statistics': STATISTICS_METHOD.format(resamples=options.bootstrap, seed=options.seed),
        'memory_plan_settle': options.settle >= PLAN_SETTLE_S and options.samples >= PLAN_SAMPLES,
        'runs_below_plan': bool(compare_mode and runs_per_app < PLAN_COMPARE_RUNS),
        'reference_scale': options.reference_scale,
        'local_state': {DEBUG_PAGES_PREF: True} if options.discards_page or options.discard else {},
    }


def build_report(method, machine, apps, runs, options, extra=None):
    labels = {key: value['label'] for key, value in apps.items()}
    stats = {key: app_stats(runs, key, labels[key], options.seed, options.bootstrap) for key in apps}
    report = {
        'schema_version': SCHEMA_VERSION,
        'tool': 'tools/benchmark_browser.py',
        'created': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
        'method': method,
        'machine': machine,
        'apps': apps,
        'build': apps['A'].get('build') or {},
        'size': apps['A'].get('size') or {},
        'runs': runs,
        'median': continuity_median(runs),
        'stats': stats,
        'comparison': comparison(runs, options.seed, options.bootstrap) if 'B' in apps else None,
        'not_measured': NOT_MEASURED,
        'caveat': ('Budgets are judged on an official build on the reference Mac, from valid runs only. A development '
                   'component build with debug checks, or a run while other work runs, shows the method and an upper '
                   'bound.'),
    }
    report.update(extra or {})
    return report


TABLE_METRICS = ('debug_endpoint_ms', 'first_page_target_ms',
                 'Startup.BrowserWindowDisplay.from_process_create_ms',
                 'Startup.BrowserWindow.FirstPaint.from_process_create_ms',
                 'Startup.FirstWebContents.NonEmptyPaint3.from_process_create_ms',
                 'memory_first_window.footprint_mib', 'memory_with_tabs.footprint_mib',
                 'memory_after_discard.footprint_mib', 'memory_with_tabs.dedup_total_mib', 'memory_with_tabs.rss_mib')


def _fmt(value):
    if value is None:
        return '-'
    return f'{value:.1f}' if isinstance(value, float) else str(value)


def format_table(report):
    lines = []
    for key, stats in report['stats'].items():
        invalid = stats['runs'] - stats['valid_runs']
        unchecked = stats.get('unchecked_runs') or 0
        lines.append(f"{key} ({stats['label']}): {stats['runs']} runs, {invalid} invalid, launch "
                     f"{report['method'].get('launch')}"
                     + (f', {unchecked} never checked for screen lock or other conditions (schema 1)' if unchecked
                        else ''))
        for item in stats['excluded']:
            lines.append(f"  run {item['order_index']} invalid: {'; '.join(item['reasons'])}")
    for run in report['runs']:
        if (run.get('stop') or {}).get('browser_may_still_run'):
            lines.append(f"WARNING: run {run['order_index']}: a browser it started may still be running "
                         f"({run['stop'].get('note')})")
    lines.append(f"{'metric':<58} {'app':<3} {'n':>3} {'median':>9} {'IQR':>8} {'min':>9} {'95% CI':>19}")
    for name in TABLE_METRICS:
        for key, stats in report['stats'].items():
            summary = stats['metrics'].get(name)
            if not summary:
                continue
            ci = summary['ci95']
            lines.append(f"{name:<58} {key:<3} {summary['n']:>3} {_fmt(summary['median']):>9} {_fmt(summary['iqr']):>8} "
                         f"{_fmt(summary['min']):>9} {(_fmt(ci[0]) + '..' + _fmt(ci[1])) if ci else '-':>19}")
    if report.get('comparison'):
        lines.append(f"{'B against A':<58} {'diff':>9} {'diff %':>8} {'needs':>9} verdict")
        notes = set()
        for name in TABLE_METRICS:
            verdict = report['comparison'].get(name)
            if not verdict:
                continue
            word = verdict['verdict']
            if verdict['real'] is not None and not verdict['enough_runs']:
                word += f' (fewer than {PLAN_COMPARE_RUNS} runs)'
            if verdict.get('unchecked_a') or verdict.get('unchecked_b'):
                word += f" [{verdict.get('unchecked_a')}/{verdict.get('unchecked_b')} runs unchecked]"
            if verdict.get('note'):
                notes.add(verdict['note'])
            lines.append(f"{name:<58} {_fmt(verdict['difference']):>9} {_fmt(verdict['difference_pct']):>8} "
                         f"{_fmt(verdict['threshold']):>9} {word}")
        lines.extend(f'Note: {note}' for note in sorted(notes))
    return '\n'.join(lines)


def describe_app(path, label):
    app = Path(path).resolve()
    if not (app / 'Contents' / 'MacOS').is_dir():
        raise SystemExit(f'Not an app bundle: {app.name}')
    info = bundle_info(app)
    refuse_arc(app, info)
    try:
        executable = bundle_executable(app, info)
    except ValueError as error:
        raise SystemExit(str(error))
    identity = app_identity(app, label, info)
    identity['build'] = build_kind(app)
    identity['size'] = dict(bundle_size(app), **component_libraries(app))
    return identity, executable


def upgrade_run(run, index):
    """A run from a saved report, with the keys this version expects. A schema 1 run (the old RSS harness) recorded no
    conditions: it is kept, marked conditions_checked false and unverified, and its devtools_ms becomes debug_endpoint_ms."""
    upgraded = new_run((run.get('launch') or {}).get('method', 'exec'))
    upgraded.update({key: value for key, value in run.items() if key != 'devtools_ms'})
    if 'devtools_ms' in run and run.get('debug_endpoint_ms') is None:
        upgraded['debug_endpoint_ms'] = run['devtools_ms']
    if run.get('error'):  # an earlier version stored exception text, which can hold paths and hosts
        upgraded['error'] = 'a failure recorded by an earlier version of this tool (its text is left out)'
        upgraded['invalid_reasons'] = [r if not str(r).startswith('run failed: ') else f"run failed: {upgraded['error']}"
                                       for r in run.get('invalid_reasons') or []]
    if 'valid' not in run:
        upgraded['valid'] = True
        upgraded['conditions_checked'] = False
        upgraded['unverified'] = ['conditions (a schema 1 report recorded none; the memory plan says such runs were '
                                  'probably taken with the screen locked)']
    for state in STATES:
        if isinstance(upgraded.get(state), dict):
            for key, kinds in STATE_KEYS.items():
                kinds = kinds if isinstance(kinds, tuple) else (kinds,)
                upgraded[state].setdefault(key, '' if str in kinds else [] if list in kinds else {} if dict in kinds
                                           else None)
    upgraded['order_index'] = run.get('order_index', index)
    upgraded['app_run_index'] = run.get('app_run_index', index)
    upgraded['first_of_app'] = run.get('first_of_app', index == 0)
    return upgraded


def offline_compare(paths, options):
    """Two saved reports: each one's app-A runs, compared as A and B."""
    reports = [json.loads(Path(p).read_text()) for p in paths]
    runs, apps = [], {}
    for key, report, path in zip(('A', 'B'), reports, paths):
        source = (report.get('apps') or {}).get('A') or {'label': Path(path).stem, 'build': report.get('build'),
                                                       'size': report.get('size')}
        apps[key] = dict(source, label=options.label if key == 'A' and options.label else
                         options.compare_label if key == 'B' and options.compare_label else source.get('label') or key)
        mine = [r for r in report.get('runs', []) if r.get('app', 'A') == 'A']
        for index, run in enumerate(mine):
            runs.append(dict(upgrade_run(run, index), app=key, label=apps[key]['label']))
    method = dict(reports[0].get('method') or {}, order='two saved reports',
                  sources=[Path(p).name for p in paths])
    return build_report(method, reports[0].get('machine') or {}, apps, runs, options)


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split('JSON schema')[0].rstrip(),
                                     epilog='The JSON schema is in the module docstring.',
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--app', help='the Crescent Browser.app to measure (A)')
    parser.add_argument('--compare-app', default='', help='a second Crescent build (B), run alternately with A')
    parser.add_argument('--compare', nargs=2, metavar=('A_JSON', 'B_JSON'), help='compare two saved reports, offline')
    parser.add_argument('--label', default='', help="a name for A in the report (default: its version)")
    parser.add_argument('--compare-label', default='', help='a name for B')
    parser.add_argument('--profile-template', help='a user-data folder to copy; never modified; no links inside')
    parser.add_argument('--runs', type=int, default=None,
                        help=f'runs per app (default 3, or {PLAN_COMPARE_RUNS} with --compare-app)')
    parser.add_argument('--tabs', type=int, default=10)
    parser.add_argument('--settle', type=float, default=8.0, help='seconds to wait before reading memory in each state')
    parser.add_argument('--samples', type=int, default=1, help='memory readings per state (the memory plan: 6)')
    parser.add_argument('--sample-interval', type=float, default=10.0, help='seconds between readings')
    parser.add_argument('--discard', type=int, default=0, help='discard this many tabs after the tabs state')
    parser.add_argument('--reason', choices=sorted(DISCARD_REASONS), default='proactive',
                        help='the discard reason (proactive: what an automatic unload uses)')
    parser.add_argument('--launch', choices=('exec', 'open'), default='exec',
                        help='exec the executable (default), or `open -n` the bundle through launchd')
    parser.add_argument('--reference-scale', type=float, default=None,
                        help="the reference display's backing scale; a run on another scale is invalid")
    parser.add_argument('--bootstrap', type=int, default=2000, help='bootstrap resamples')
    parser.add_argument('--seed', type=int, default=0, help='bootstrap seed')
    parser.add_argument('--no-dedup', dest='dedup', action='store_false', help='skip `footprint -j`')
    parser.add_argument('--no-discards-page', dest='discards_page', action='store_false',
                        help="don't open chrome://discards without --discard (no Chromium dumps, no hidden-page check)")
    parser.add_argument('--allow-network', action='store_true', help='let hosts other than benchN.test resolve')
    parser.add_argument('--arc', default='', help='path of Arc.app, for its installed size only (Arc is never launched)')
    parser.add_argument('--out', default='')
    parser.add_argument('--flag', action='append', default=[], help='an extra browser switch')
    args = parser.parse_args(argv)
    if not args.compare and (not args.app or not args.profile_template):
        parser.error('--app and --profile-template are required (or --compare A_JSON B_JSON)')
    if args.tabs < 0 or args.discard < 0 or args.samples < 1:
        parser.error('--tabs and --discard must be 0 or more, --samples 1 or more')
    return args


def emit(report, out):
    errors = validate_report(report)
    if errors:
        print('The report does not match its schema:\n  ' + '\n  '.join(errors[:20]), file=sys.stderr)
    text = json.dumps(report, indent=2)
    table = format_table(report)
    if out:
        Path(out).write_text(text + '\n')
        print(table)
        print(f'Wrote {Path(out).name}')
    else:
        print(table, file=sys.stderr)
        print(text)


def main(argv=None, host=None):
    args = parse_args(argv)
    if args.compare:
        emit(offline_compare(args.compare, args), args.out)
        return 0
    if sys.platform != 'darwin' and host is None:
        sys.exit('This harness measures macOS builds; only --compare runs elsewhere.')
    template = Path(args.profile_template)
    if not template.is_dir():
        sys.exit('The profile template is not a folder.')
    try:
        check_template(template)
    except TemplateError as error:
        sys.exit(str(error))
    apps, executables = {}, {}
    for key, path, label in (('A', args.app, args.label), ('B', args.compare_app, args.compare_label)):
        if path:
            identity, executables[key] = describe_app(path, label)
            identity['label'] = label or identity.get('version') or key
            apps[key] = identity
            apps[key]['_path'] = Path(path).resolve()
    compare_mode = 'B' in apps
    runs_per_app = args.runs if args.runs is not None else (PLAN_COMPARE_RUNS if compare_mode else 3)
    if compare_mode and runs_per_app < PLAN_COMPARE_RUNS:
        print(f'Note: {runs_per_app} runs per app; a comparison needs at least {PLAN_COMPARE_RUNS}.', file=sys.stderr)
    host = host or MacHost()
    order = alternate(list(apps), runs_per_app)
    runs, counts = [], collections.Counter()
    for index, key in enumerate(order):
        run = run_once(apps[key]['_path'], executables[key], template, args, host)
        run.update(app=key, label=apps[key]['label'], order_index=index, app_run_index=counts[key],
                   first_of_app=counts[key] == 0)
        counts[key] += 1
        run['invalid_reasons'] = invalid_reasons(run, args.reference_scale)
        run['unverified'] = unverified(run)
        run['valid'] = not run['invalid_reasons']
        runs.append(run)
        footprint = (run.get('memory_with_tabs') or run.get('memory_first_window') or {}).get('footprint_mib')
        print(f"run {index + 1}/{len(order)} {key}: endpoint {_fmt(run['debug_endpoint_ms'])} ms, footprint "
              f"{_fmt(footprint)} MiB, {'valid' if run['valid'] else 'invalid: ' + '; '.join(run['invalid_reasons'])}",
              file=sys.stderr)
    for identity in apps.values():
        identity.pop('_path', None)
    extra = {}
    if args.arc and Path(args.arc).is_dir():
        extra['arc_installed'] = bundle_size(args.arc)
    report = build_report(method_block(args, runs_per_app, compare_mode), read_machine(host), apps, runs, args, extra)
    emit(report, args.out)
    if any((run.get('stop') or {}).get('browser_may_still_run') for run in runs):
        print('WARNING: a browser this harness started may still be running; see the runs marked invalid.',
              file=sys.stderr)
        return 3
    return 0


if __name__ == '__main__':
    sys.exit(main())
