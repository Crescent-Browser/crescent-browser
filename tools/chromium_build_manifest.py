"""Bind development packages to a successful chrome build's inputs/output."""
from contextlib import contextmanager
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import time

if os.name == 'nt':
    import msvcrt
else:
    import fcntl

sys.path.insert(0, str(Path(__file__).resolve().parent))
import patch_stream
from overlay_files import owned_files

MANIFEST = 'crescent-chrome-build.json'
# What a Windows component build needs next to chrome.exe and its libraries and paks.
WINDOWS_FILES = ('icudtl.dat', 'snapshot_blob.bin', 'v8_context_snapshot.bin')
WINDOWS_FOLDERS = ('locales', 'resources', 'MEIPreload', 'PrivacySandboxAttestationsPreloaded')


def args_file(root):
    """The development GN settings of this system."""
    return root / ('tools/chromium-args.windows.gn' if os.name == 'nt' else 'tools/chromium-args.gn')


def incremental_plan_environment(environment):
    # %u is remaining work, while %t is total work. Inherited user formats
    # must not change the denominator trusted by the small-build gate.
    return {**environment, 'NINJA_STATUS': '[%f/%t] '}


def check_small_incremental_plan(output, limit=100):
    """Fail closed on unknown Ninja output or an unexpectedly broad rebuild."""
    counts = [int(value) for value in re.findall(r'^\[\d+/(\d+)\]', output, re.M)]
    if not counts and 'ninja: no work to do.' not in output:
        raise ValueError('Cannot verify the incremental action count; use a normal build.')
    if counts and max(counts) > limit:
        raise ValueError(f'Incremental plan exceeds {limit} actions; use a normal build with more free space.')
    return max(counts, default=0)


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(chunk)
    return value.hexdigest()


@contextmanager
def build_lock(out):
    out.mkdir(parents=True, exist_ok=True)
    with (out / '.crescent-build.lock').open('a') as lock:
        try:
            if os.name == 'nt':
                lock.seek(0)  # msvcrt locks bytes from the current position: every holder must name the same one
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except (BlockingIOError, PermissionError):
            raise ValueError('Another Crescent build or packaging operation is running.')
        try:
            yield
        finally:
            if os.name == 'nt':
                lock.seek(0)
                msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(lock, fcntl.LOCK_UN)


def capture_inputs(root, source, out):
    pin = json.loads((root / 'tools/chromium-target.json').read_text(encoding='utf-8'))
    revision = subprocess.check_output(
        ['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if revision != pin['revision']:
        raise ValueError('Source revision differs from the verified pin.')
    patches = sorted((root / 'chromium/patches').glob('*.patch'))
    # As one stack, last patch first: stacked patches undo in reverse order,
    # and a file in two patches or a stale patch fails here.
    ok, message = patch_stream.check(source, patches, reverse=True)
    if not ok:
        raise ValueError('Patches are not fully applied (as one stack): ' + message)
    settings = args_file(root)
    if digest(settings) != digest(out / 'args.gn'):
        raise ValueError(f'Compiler output settings differ from {settings.name}.')
    # Check the actual staged adapter against its owned source, not only the
    # staging marker. These untracked files are absent from git diff HEAD.
    owned = owned_files(root)
    staged = source / 'crescent'
    names = {p.relative_to(staged).as_posix() for p in staged.rglob('*')
             if p.is_file() and p.name != '.crescent-overlay.json'}
    if names != set(owned):
        raise ValueError('Staged Crescent file set differs; run stage-chromium.py.')
    overlay = {name: digest(path) for name, path in sorted(owned.items())}
    if any(digest(staged / name) != value for name, value in overlay.items()):
        raise ValueError('Staged Crescent sources differ; run stage-chromium.py.')
    diff = subprocess.check_output(
        ['git', '-C', str(source), 'diff', '--binary', 'HEAD', '--'])
    return {
        'sourceRevision': revision,
        'targetPinSha256': digest(root / 'tools/chromium-target.json'),
        'argsSha256': digest(settings),
        'patches': {p.name: digest(p) for p in patches},
        'sourceDiffSha256': hashlib.sha256(diff).hexdigest(),
        'overlay': overlay,
    }


def artifact_hashes(out, windows=os.name == 'nt'):
    if windows:
        program = out / 'chrome.exe'
        libraries = sorted(out.glob('*.dll'))
        if not program.is_file() or not libraries:
            raise ValueError('Missing chrome.exe or component libraries.')
        files = [program, *libraries, *sorted(out.glob('*.pak'))]
        files += [out / name for name in WINDOWS_FILES if (out / name).is_file()]
        for name in WINDOWS_FOLDERS:
            files += sorted((out / name).rglob('*'))
    else:
        app = out / 'Crescent Browser.app'
        libraries = sorted(out.glob('*.dylib'))
        if not (app / 'Contents/MacOS/Crescent Browser').is_file() or not libraries:
            raise ValueError('Missing chrome app or component libraries.')
        files = sorted(app.rglob('*')) + libraries
    result = {}
    for path in files:
        name = path.relative_to(out).as_posix()
        if path.is_symlink():
            result[name] = {'symlink': str(path.readlink())}
        elif path.is_file():
            result[name] = {'sha256': digest(path)}
    return result


def complete_build(root, source, out, started_inputs):
    # Called only after ninja chrome exits zero. A no-op incremental success
    # also checks the dependency graph and can certify a pre-manifest build.
    if capture_inputs(root, source, out) != started_inputs:
        raise ValueError('Build inputs changed during compilation; rebuild before packaging.')
    manifest = {
        'schemaVersion': 1, 'target': 'chrome', 'exitCode': 0,
        'completedAt': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
        'inputs': started_inputs, 'artifacts': artifact_hashes(out),
    }
    temporary = out / (MANIFEST + '.tmp')
    temporary.write_bytes((json.dumps(manifest, indent=2) + '\n').encode())
    temporary.replace(out / MANIFEST)
    return manifest


def verified_build(root, source, out):
    path = out / MANIFEST
    if not path.is_file():
        raise ValueError('No completed chrome build manifest. Run tools/build-chromium.py.')
    manifest = json.loads(path.read_text(encoding='utf-8'))
    if (manifest.get('schemaVersion') != 1 or manifest.get('target') != 'chrome'
            or manifest.get('exitCode') != 0):
        raise ValueError('Not a successful chrome build manifest; rebuild first.')
    if manifest.get('inputs') != capture_inputs(root, source, out):
        raise ValueError('Inputs changed since the completed chrome build; rebuild first.')
    if manifest.get('artifacts') != artifact_hashes(out):
        raise ValueError('App or component libraries changed since the completed build; rebuild first.')
    return manifest
