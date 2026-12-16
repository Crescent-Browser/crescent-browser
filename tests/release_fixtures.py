"""Shared helpers for the release tool tests (no test cases here).

`build_app` rebuilds the recorded code layout of a built Crescent Browser.app
(tests/fixtures/crescent-app-layout.json) as a real folder tree. With
`real_code=True` every Mach-O place holds a tiny real executable or library
(compiled once with clang, else a copy of /usr/bin/true), so `codesign` can sign
and verify the whole app; otherwise each holds only a Mach-O header, enough for
the planner."""
import json
import os
import plistlib
import shutil
import hashlib
import subprocess
import sys
import tarfile
import tempfile
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAYOUT = json.loads((ROOT / 'tests/fixtures/crescent-app-layout.json').read_text())
HEADER = b'\xcf\xfa\xed\xfe' + b'\0' * 12
_CODE = {}


def is_macos():
    return sys.platform == 'darwin'


def has_tools(*names):
    return all(shutil.which(name) for name in names)


def main_checkout():
    """The repository's main checkout (where the Chromium build lives) when this is
    a linked worktree; else ROOT."""
    try:
        common = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                                capture_output=True, text=True, check=True).stdout.strip()
        return Path(common).parent
    except (OSError, subprocess.CalledProcessError):
        return ROOT


def built_app():
    """The built development app (read only), from CRESCENT_BUILT_APP or the usual
    out folder of this or the main checkout, or None."""
    if os.environ.get('CRESCENT_BUILT_APP'):
        path = Path(os.environ['CRESCENT_BUILT_APP'])
        return path if path.is_dir() else None
    for base in (ROOT, main_checkout()):
        path = base / '.cache/chromium/src/out/Crescent/Crescent Browser.app'
        if path.is_dir():
            return path
    return None


def code(kind):
    """Bytes of a tiny real Mach-O ('exe' or 'lib')."""
    if kind not in _CODE:
        with tempfile.TemporaryDirectory(prefix='crescent-test-code-') as tmp:
            source = Path(tmp) / 'm.c'
            source.write_text('int crescent_test(void) { return 0; }\nint main(void) { return crescent_test(); }\n')
            out = Path(tmp) / kind
            flags = ['-dynamiclib'] if kind == 'lib' else []
            try:
                subprocess.run(['clang', *flags, '-o', str(out), str(source)], check=True, capture_output=True)
                _CODE[kind] = out.read_bytes()
            except (OSError, subprocess.CalledProcessError):
                _CODE[kind] = Path('/usr/bin/true').read_bytes()
    return _CODE[kind]


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def build_app(root, real_code=False, bundle_id=None, version=None, minimum_system=None, update_build=None):
    """The recorded layout under `root`; returns the app path. `bundle_id` replaces
    the development identifier prefix (com.crescentbrowser.macos.dev)."""
    app = Path(root) / LAYOUT['app']
    for relative in LAYOUT['bundles']:
        (app / relative).mkdir(parents=True, exist_ok=True)
    for relative in LAYOUT['macho']:
        if real_code:
            data = code('lib' if relative.endswith('.dylib') or relative.endswith('Framework') else 'exe')
        else:
            data = HEADER
        write(app / relative, data)
        (app / relative).chmod(0o755)
    for relative, info in LAYOUT['plists'].items():
        info = dict(info)
        if bundle_id:
            info['CFBundleIdentifier'] = info['CFBundleIdentifier'].replace('com.crescentbrowser.macos.dev', bundle_id, 1)
        if relative == 'Contents/Info.plist':
            info.update({'CrProductDirName': 'Crescent', 'CFBundleName': 'Crescent', 'CFBundleDisplayName': 'Crescent Browser'})
            if version:
                info['CFBundleShortVersionString'] = version
            if minimum_system:
                info['LSMinimumSystemVersion'] = minimum_system
            if update_build is not None:
                info['CrescentUpdateBuild'] = update_build
        write(app / relative, plistlib.dumps(info))
    for relative in LAYOUT['scripts']:
        write(app / relative, b'#!/bin/sh\n')
    for relative, target in LAYOUT['symlinks'].items():
        link = app / relative
        link.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(target)
    return app


def clone(source, destination):
    """APFS clone of a folder (`cp -cR`, no extra space); falls back to a copy."""
    destination.parent.mkdir(parents=True, exist_ok=True)
    if subprocess.run(['cp', '-cR', str(source), str(destination)], capture_output=True).returncode:
        shutil.copytree(source, destination, symlinks=True)
    return destination


def app_archive(app, directory, name='crescent-macos-arm64-app.tar'):
    """A real archive of `app` as the build job makes it (ci_build.py product: a PAX tar holding `Crescent Browser.app`)."""
    path = Path(directory) / name
    path.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(path, 'w', format=tarfile.PAX_FORMAT) as tar:
        tar.add(app, arcname='Crescent Browser.app')
    return path


def build_record(path, archive, args_gn, commit, version='0.1.0'):
    """The build job's record (build.json) of `archive`, `args_gn` and `commit`, as assemble.py check-build verifies it."""
    archive, args_gn = Path(archive), Path(args_gn)
    Path(path).write_text(json.dumps({
        'platform': 'macos', 'cpu': 'arm64', 'release': True, 'sourceCommit': commit, 'version': version,
        'argsSha256': hashlib.sha256(args_gn.read_bytes()).hexdigest(),
        'payload': {'file': archive.name, 'size': archive.stat().st_size, 'sha256': hashlib.sha256(archive.read_bytes()).hexdigest()}}))
    return Path(path)


# A stand-in `codesign` for DISK IMAGES, so that no real signing tool is ever started. It keeps an image's "signature" as a trailer
# appended to the image's bytes, as real signing changes them: signing appends it, `-d --verbose=2` prints what it says in
# codesign's own format (to stderr), `--verify --strict` fails when the bytes before the trailer changed since, and what is appended
# AFTER the trailer (a stapled ticket) does not matter. It signs as the identity named by `--sign` (the team is the one in the
# name's last parentheses) and refuses to sign over a signature without `--force`, as codesign does. Anything that is not a `.dmg`
# is refused (the app's signing is never run here), unless FAKE_CODESIGN_PASSTHROUGH names the real tool for it to hand over to.
# FAKE_CODESIGN_STATE is a folder; every call is appended to its calls.jsonl. FAKE_CODESIGN_FAIL: `sign` (signing fails),
# `display` (the signature cannot be read), FAKE_CODESIGN_ECHO: text a chatty tool prints on every call.
SIGNATURE_MARK = b'\n#STAND-IN-CODESIGN-SIGNATURE '
FAKE_IMAGE_CODESIGN = textwrap.dedent('''\
    #!@PYTHON@
    import hashlib, json, os, re, sys
    from pathlib import Path
    args = sys.argv[1:]
    state = Path(os.environ['FAKE_CODESIGN_STATE'])
    with (state / 'calls.jsonl').open('a') as stream:
        stream.write(json.dumps(args) + '\\n')
    if os.environ.get('FAKE_CODESIGN_ECHO'):
        sys.stderr.write('stand-in codesign says: ' + os.environ['FAKE_CODESIGN_ECHO'] + '\\n')
    MARK = @MARK@
    target = Path(args[-1])
    if target.suffix != '.dmg':
        real = os.environ.get('FAKE_CODESIGN_PASSTHROUGH')
        if real:
            os.execv(real, [real, *args])
        sys.stderr.write('stand-in codesign: not a disk image: ' + str(target) + '\\n')
        sys.exit(2)

    def read():
        data = target.read_bytes()
        at = data.rfind(MARK)
        if at < 0:
            return data, None
        end = data.find(b'\\n', at + len(MARK))
        return data[:at], json.loads(data[at + len(MARK):end if end >= 0 else len(data)])

    body, record = read()
    if '-d' in args:
        if os.environ.get('FAKE_CODESIGN_FAIL') == 'display':
            sys.stderr.write(str(target) + ': internal error in Code Signing subsystem\\n')
            sys.exit(1)
        if record is None:
            sys.stderr.write(str(target) + ': code object is not signed at all\\n')
            sys.exit(1)
        lines = ['Executable=' + str(target), 'Identifier=' + target.stem, 'Format=disk image']
        if record['adhoc']:
            lines += ['CodeDirectory v=20400 size=300 flags=0x2(adhoc) hashes=3+0 location=embedded', 'Signature=adhoc',
                      'Info.plist=not bound', 'TeamIdentifier=not set']
        else:
            lines += ['CodeDirectory v=20100 size=300 flags=0x0(none) hashes=3+0 location=embedded', 'Signature size=9000',
                      'Authority=' + record['authority'], 'Authority=Developer ID Certification Authority',
                      'Authority=Apple Root CA']
            if record['timestamp'] is True:
                lines.append('Timestamp=Dec 2, 2026 at 10:00:00')
            elif record['timestamp'] is not False:
                lines.append('Timestamp=' + str(record['timestamp']))  # a marker with no date: empty, `none`
            lines += ['Info.plist=not bound', 'TeamIdentifier=' + record['team']]
        sys.stderr.write('\\n'.join(lines) + '\\n')
        sys.exit(0)
    if '--verify' in args:
        if record is None:
            sys.stderr.write(str(target) + ': code object is not signed at all\\n')
            sys.exit(1)
        if hashlib.sha256(body).hexdigest() != record['content']:
            sys.stderr.write(str(target) + ': invalid signature (code or signature have been modified)\\n')
            sys.exit(1)
        sys.exit(0)
    if '--sign' in args:
        if os.environ.get('FAKE_CODESIGN_FAIL') == 'sign':
            sys.stderr.write(str(target) + ': errSecInternalComponent\\n')
            sys.exit(1)
        if record is not None and '--force' not in args:
            sys.stderr.write(str(target) + ': is already signed\\n')
            sys.exit(1)
        identity = args[args.index('--sign') + 1]
        team = re.search(r'\\(([A-Z0-9]{10})\\)$', identity)
        stamped = '--timestamp' in args
        record = {'authority': identity, 'team': team.group(1) if team else 'UNKNOWN000', 'timestamp': stamped,
                  'adhoc': identity == '-', 'content': hashlib.sha256(body).hexdigest()}
        target.write_bytes(body + MARK + json.dumps(record).encode() + b'\\n')
        sys.exit(0)
    sys.exit(64)
''').replace('@PYTHON@', sys.executable).replace('@MARK@', repr(SIGNATURE_MARK))


def install_image_codesign(directory, state, passthrough=None):
    """The stand-in `codesign` in `directory` (put it first on PATH), recording its calls in the folder `state`; returns the
    environment it needs. `calls` below reads what it was asked."""
    directory, state = Path(directory), Path(state)
    directory.mkdir(parents=True, exist_ok=True)
    state.mkdir(parents=True, exist_ok=True)
    tool = directory / 'codesign'
    tool.write_text(FAKE_IMAGE_CODESIGN)
    tool.chmod(0o755)
    env = {'FAKE_CODESIGN_STATE': str(state)}
    if passthrough:
        env['FAKE_CODESIGN_PASSTHROUGH'] = str(passthrough)
    return env


def codesign_calls(state):
    """Every call the stand-in `codesign` has had, as argument lists."""
    path = Path(state) / 'calls.jsonl'
    return [json.loads(line) for line in path.read_text().splitlines()] if path.is_file() else []


def signing_calls(state):
    """The calls among them that sign (not the ones that only read or verify)."""
    return [call for call in codesign_calls(state) if '--sign' in call]


def stand_in_sign(image, authority, team, *, timestamp=True, adhoc=False):
    """Put on `image` the signature the stand-in `codesign` would have made (by another identity, say), appended to its bytes.
    `timestamp`: True (a dated Timestamp line), False (no line), or the text a marker line carries (`''`, `none`)."""
    image = Path(image)
    body = image.read_bytes()
    record = {'authority': authority, 'team': team, 'timestamp': timestamp, 'adhoc': adhoc,
              'content': hashlib.sha256(body).hexdigest()}
    image.write_bytes(body + SIGNATURE_MARK + json.dumps(record).encode() + b'\n')


def stand_in_unsigned(image):
    """The image's bytes with the stand-in signature taken off (what an unsigned image is)."""
    image = Path(image)
    data = image.read_bytes()
    at = data.rfind(SIGNATURE_MARK)
    image.write_bytes(data[:at] if at >= 0 else data)
