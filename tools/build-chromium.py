#!/usr/bin/env python3
"""Generate/build the pinned Chromium checkout, with local caches and disk guard."""
import argparse
import difflib
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time
from chromium_build_manifest import MANIFEST, args_file, build_lock, capture_inputs, complete_build, check_small_incremental_plan, incremental_plan_environment
if os.name == 'nt':
    import windows_job

root = Path(__file__).resolve().parents[1]
windows = os.name == 'nt'
preset = args_file(root)
preset_name = 'tools/' + preset.name
# Windows: a build may use every CPU. macOS keeps 1..8; 6 stays the default on both.
most_jobs = (os.cpu_count() or 8) if windows else 8
if windows:
    sys.stdout.reconfigure(errors='replace')  # a console code page cannot print everything Ninja writes
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--target', choices=('chrome', 'quarantine_lifecycle_smoke', 'browser_import_smoke', 'import_smoke', 'extension_import_smoke', 'pin_state_smoke', 'sidebar_shortcut_smoke', 'command_registry_smoke', 'file_keybindings_smoke', 'file_keybindings_menu_smoke', 'link_copy_smoke', 'workspace_registry_smoke', 'settings_icon_smoke', 'settings_actions_smoke', 'command_bar_smoke', 'command_bar_look_smoke', 'command_bar_placement_smoke', 'theme_smoke', 'theme_files_smoke', 'user_themes_smoke', 'theme_save_smoke', 'theme_live_smoke', 'theme_css_smoke', 'theme_sync_smoke', 'config_sync_files_smoke', 'config_link_smoke', 'site_icon_store_smoke', 'sync_icon_smoke', 'sync_entry_smoke', 'sync_entry_files_smoke', 'sync_entry_rows_smoke', 'sync_entry_host_smoke', 'sync_entry_hosts_smoke', 'sync_entry_modes_smoke', 'sync_entry_tables_smoke', 'entry_sync_smoke', 'config_entries_smoke', 'config_history_smoke', 'sync_dev_record_smoke', 'sidebar_header_smoke', 'attention_dot_smoke', 'site_preview_smoke', 'sidebar_policy_smoke', 'download_choices_smoke', 'download_rules_smoke', 'page_bar_policy_smoke', 'shortcut_tooltip_policy_smoke', 'favicon_import_smoke', 'request_policy_smoke', 'native_messaging_smoke', 'keyboard_policy_smoke', 'residency_smoke', 'memory_relief_smoke', 'cloud_account_smoke', 'keychain_namespace_smoke', 'snapshot_policy_smoke', 'archive_expiry_smoke', 'snapshot_cleanup_smoke', 'snapshot_pdf_smoke', 'archive_record_smoke', 'archive_sequence_smoke', 'sync_core_smokes', 'vpn_route_smoke', 'sync_network_smoke', 'phone_sync_snooze_smoke', 'all_snoozed_smoke', 'snoozed_tab_smoke', 'closing_groups_smoke', 'crash_recovery_smoke', 'last_tab_smoke', 'phone_sync_delete_smoke', 'profile_delete_smoke', 'content_blocking_smoke', 'config_service_smoke', 'config_reset_smoke', 'file_settings_smoke', 'modes_smoke', 'links_file_smoke', 'rules_file_smoke', 'commands_file_smoke', 'hooks_smoke', 'themed_smoke', 'config_core_smoke', 'config_loader_core_smoke', 'default_browser_trial_smoke', 'crescent_cli', 'safe_mode_smoke', 'menus_file_smoke', 'script_runner_smoke', 'secrets_smoke', 'secret_field_smoke', 'pages_smoke', 'start_pages_smoke', 'command_actions_smoke', 'command_providers_smoke', 'live_script_smoke', 'script_widgets_smoke', 'control_smoke', 'mods_service_smoke', 'code_trust_smoke', 'mod_api_smoke', 'superboost_smoke', 'mods_settings_smoke', 'mod_panels_smoke', 'key_sequences_smoke', 'key_hold_smoke', 'crash_note_smoke', 'shared_files_smoke', 'page_recording_smoke'), default='chrome')
parser.add_argument('--generate-only', action='store_true')
parser.add_argument('--incremental-only', action='store_true', help='Require an existing build and a verified plan of at most 100 Ninja actions; 16 GiB start floor')
parser.add_argument('--jobs', type=int, choices=range(1, most_jobs + 1), default=min(6, most_jobs))
parser.add_argument('--update-args', action='store_true', help=f'Replace the existing out dir args.gn with {preset_name} in place: prints the diff, keeps the out dir, records the previous args under build/, needs the full start floor and cannot combine with --incremental-only')
args = parser.parse_args()
if windows and args.target in ('native_messaging_smoke', 'keychain_namespace_smoke'):
    parser.error(f'{args.target} is not built on Windows: it checks folders and Keychain items that only other systems have')
if args.update_args and args.incremental_only:
    parser.error('--update-args rebuilds whatever the new settings change; it cannot be --incremental-only')
cache = root / '.cache'
if windows:
    cache = cache.resolve()  # through the junction: the short path keeps file names under Windows' limit
source = cache / 'chromium/src'
pin = json.loads((root / 'tools/chromium-target.json').read_text(encoding='utf-8'))
actual = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
if actual != pin['revision']:
    sys.exit('Source revision differs from the verified pin.')
# Chromium's own keys in the staged sources against the copy the command registry is checked with, and the priorities (issue #282). Hosted CI has no patched
# checkout, so a drift is caught here.
if subprocess.run([sys.executable, '-B', str(root / 'tests/command_registry_defaults_test.py'), 'Sources'],
                  env={**os.environ, 'CRESCENT_CHROMIUM_SRC': str(source), **({'PYTHONUTF8': '1'} if windows else {})}).returncode:
    sys.exit('The command registry was checked against other accelerator tables, or the sources are not staged; see above.')
state = json.loads(subprocess.check_output([sys.executable, str(root / 'tools/chromium-preflight.py')], text=True))
if not state['readyToBuild']:
    sys.exit('Visual Studio / Windows SDK preflight failed; see tools/chromium-preflight.py.' if windows else 'Xcode preflight failed.')
os.environ.update(state.get('toolchainEnvironment', {}))  # Windows: toolchain and git settings for this process and its children
out = source / 'out/Crescent'
minimum_free = 17 if (out / '.ninja_log').exists() else 25
if args.incremental_only:
    if not (out / '.ninja_log').exists():
        sys.exit('Incremental-only mode requires an existing build.')
    minimum_free = 16
if state['freeDiskGiB'] < minimum_free:
    sys.exit(f'Need {minimum_free} GiB free to start/resume; the running build stops below 15 GiB.')

env = os.environ.copy()
env.update({
    'PATH': str(cache / 'depot_tools') + os.pathsep + env['PATH'],
    'DEPOT_TOOLS_UPDATE': '0', 'DEPOT_TOOLS_METRICS': '0',
    'DEPOT_TOOLS_COLLECT_METRICS': '0', 'PYTHONUNBUFFERED': '1',
    'CIPD_CACHE_DIR': str(cache / 'cipd'),
    'VPYTHON_VIRTUALENV_ROOT': str(cache / 'vpython'),
})
if not windows:
    env['DEVELOPER_DIR'] = state['developerDirectory']
env.pop('GIT_CACHE_PATH', None)
# The host exports an old CLT SDKROOT and /usr/local/lib as LIBRARY_PATH. Use
# GN's selected Xcode SDK and declared dependencies instead of those globals.
for key in ('SDKROOT', 'LIBRARY_PATH', 'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH'):
    env.pop(key, None)
out.mkdir(parents=True, exist_ok=True)
settings = preset.read_bytes()  # bytes: the manifest compares the digests of this file and the out dir's copy
log_path = root / 'build/chromium-build.log'
log_path.parent.mkdir(exist_ok=True)
previous = (out / 'args.gn').read_bytes() if (out / 'args.gn').exists() else None
if previous is not None and previous != settings:
    if not args.update_args:
        sys.exit(f'Existing output settings differ; refusing overwrite. Review {preset_name} and rerun with --update-args to change them in place.')
    # The out dir is kept, so only what the new settings change is rebuilt.
    # The start floor above is already the full one (never the incremental one).
    sys.stdout.writelines(difflib.unified_diff(previous.decode('utf-8', 'replace').splitlines(keepends=True),
                                               settings.decode('utf-8').splitlines(keepends=True),
                                               'out/Crescent/args.gn (current)', f'{preset_name} (new)'))
    saved = root / 'build' / time.strftime('chromium-args.previous-%Y%m%dT%H%M%SZ.gn', time.gmtime())
    saved.write_bytes(previous)
    print(f'Previous settings saved to {saved}', flush=True)
elif args.update_args:
    print(f'Output settings already match {preset_name}.', flush=True)
state_path = root / 'build/chromium-build-state.json'

def record(value):
    value.update({'target': args.target, 'revision': actual,
                  'updatedAt': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())})
    temporary = state_path.with_suffix('.tmp')
    temporary.write_bytes((json.dumps(value, indent=2) + '\n').encode())
    temporary.replace(state_path)

def run(command):
    with log_path.open('a', encoding='utf-8') as log:
        log.write('\nRunning: ' + ' '.join(command) + '\n')
        log.flush()
        group = {'creationflags': subprocess.CREATE_NEW_PROCESS_GROUP} if windows else {'start_new_session': True}
        child = subprocess.Popen(command, cwd=source, env=env, stdout=log,
                                 stderr=subprocess.STDOUT, **group)
        job = None
        phase = 'generate' if Path(command[0]).stem == 'gn' else 'compile'
        stop_reason = None

        def stop(*_):
            if windows:
                windows_job.stop(child, job, 15)
            elif child.poll() is None:
                os.killpg(child.pid, signal.SIGTERM)
                try:
                    child.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid, signal.SIGKILL)
                    child.wait()

        try:  # from here on, whatever fails stops the child before the build lock is released
            if windows:
                job = windows_job.Job(child)
            for name in ('SIGTERM', 'SIGBREAK') if windows else ('SIGTERM',):
                signal.signal(getattr(signal, name), lambda *_: (stop(), sys.exit(143)))
            record({'state': 'running', 'phase': phase, 'pid': child.pid})
            last_report = time.monotonic()
            while child.poll() is None:
                free = shutil.disk_usage(cache if windows else root).free / 1024**3
                if free < 15:
                    stop_reason = 'disk-space floor'
                    stop()
                    sys.exit('Stopped at 15 GiB free-space floor; build can resume.')
                if time.monotonic() - last_report >= 30:
                    with log_path.open('rb') as tail:
                        tail.seek(max(0, log_path.stat().st_size - 8192))
                        lines = tail.read().decode(errors='replace').splitlines()
                    print(f'{free:.1f} GiB free; ' + (lines[-1] if lines else 'building'), flush=True)
                    record({'state': 'running', 'phase': phase, 'pid': child.pid,
                            'freeDiskGiB': round(free, 1), 'progress': lines[-1] if lines else ''})
                    last_report = time.monotonic()
                time.sleep(2)
            if child.returncode:
                print(f'Failed ({child.returncode}); see {log_path}', flush=True)
                return child.returncode
        finally:
            stop()
            record({'state': 'finished' if child.returncode == 0 else 'stopped',
                    'phase': phase, 'exitCode': child.returncode, 'reason': stop_reason})
    return 0

def build():
    with build_lock(out):
        (out / 'args.gn').write_bytes(settings)
        # Invalidate before GN or any target can change shared browser outputs.
        # Failed, interrupted and generate-only runs must never leave a usable
        # success receipt from an earlier build.
        (out / MANIFEST).unlink(missing_ok=True)
        inputs = capture_inputs(root, source, out)
        print(f'Build log: {log_path}', flush=True)
        status = run([str(source / ('buildtools/win/gn.exe' if windows else 'buildtools/mac/gn')), 'gen', str(out)])
        if status or args.generate_only:
            return status
        ninja = str(source / ('third_party/ninja/ninja.exe' if windows else 'third_party/ninja/ninja'))
        if args.incremental_only:
            plan = subprocess.check_output([ninja, '-C', str(out), '-n', args.target], cwd=source,
                                           env=incremental_plan_environment(env), text=True, encoding='utf-8', errors='replace')
            count = check_small_incremental_plan(plan)
            print(f'Verified small incremental plan: {count} actions; 15 GiB running floor retained.', flush=True)
        status = run([ninja, '-C', str(out), '-j', str(args.jobs), args.target])
        if status == 0 and args.target == 'chrome':
            complete_build(root, source, out, inputs)
            print(f'Verified build manifest: {out / MANIFEST}', flush=True)
        print(f'{args.target} build exit: {status}', flush=True)
        return status

try:
    sys.exit(build())
except (ValueError, OSError) as error:
    sys.exit(str(error))
