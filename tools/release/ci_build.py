#!/usr/bin/env python3
"""Build Crescent's Chromium for a release on a GitHub-hosted runner, in stages that fit the runner's time limit.

A job on a GitHub-hosted runner may run for at most 6 hours, and an official build (ThinLTO, PGO, one framework instead of
loose libraries) takes longer than that on most runner sizes. So `.github/workflows/release-chromium.yml` runs the build as
a chain of stage jobs. Each stage checks out the pinned source, adds Crescent's files and patches, restores the output
folder the previous stage left, runs Ninja until its time budget is spent, and passes the output folder on. The stage whose
Ninja finishes passes on the product instead: the app, the installer or the Linux files.

  ci_build.py args --platform P [--release]                  print the args.gn a stage builds with (runs anywhere)
  ci_build.py free-disk --platform P [--need-gib N] [--xcode X]
                                                             make room on the runner, then check the free space
  ci_build.py checkout --platform P                          depot_tools and the Chromium source at the pinned revisions
  ci_build.py unpack-state --platform P --stage N --file F   restore the output folder stage N left
  ci_build.py prepare --platform P [--release]               Crescent's files and patches, args.gn, source times, gn gen
  ci_build.py build --platform P --stop-at EPOCH [--last]    Ninja until done or EPOCH; writes done=true|false
  ci_build.py pack-state --platform P --stage N --file F     archive the output folder for the next stage
  ci_build.py product --platform P --out-dir D [--version V] collect what the packaging job needs
  ci_build.py check-identity --keychain K --identity I       the keychain holds exactly that one signing identity

Why a restored output folder is not rebuilt from scratch: Ninja rebuilds an output when an input is newer than it, and a fresh
checkout stamps every file with the time it was written. So `prepare` gives every source file (everything under src except
out/) one fixed time, older than any output, and the state archive keeps each output's own time. The checkout is pinned
(tools/chromium-target.json), so every stage gets the same bytes. On macOS every stage builds with the Xcode the first one
chose, and stops at once if a newer runner image no longer has it. Windows and Linux compile partly against the image's
system software: after an image update a later stage rebuilds what Ninja sees as changed, or fails on a folder that is gone,
and the release is then started again (neither has run on a runner).

`--release` builds the production identity (com.crescentbrowser.macos, docs/identifiers.md) instead of the development one
the patches set, and `product --version` writes the release version into the app. A macOS build without `--release` also
keeps its data in its own directory (`Crescent CI Test`), not the `Crescent` one that only releases use. Everything
except `args` and `check-identity` changes the machine (deletes preinstalled software, writes .cache), so it refuses to run
outside GitHub Actions.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import platform as host
import plistlib
import posixpath
import re
import shutil
import signal
import stat
import subprocess
import sys
import tarfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import check_args_preset  # noqa: E402

CACHE = ROOT / '.cache'
CHECKOUT = CACHE / 'chromium'
SOURCE = CHECKOUT / 'src'
OUT_NAME = 'out/Release'
DEPOT = CACHE / 'depot_tools'
PIN = ROOT / 'tools/chromium-target.json'
PRESET = ROOT / 'tools/chromium-args.production.gn'
DEPOT_TOOLS_URL = 'https://chromium.googlesource.com/chromium/tools/depot_tools.git'
GIB = 1024 ** 3
# 2000-01-01T00:00:00Z: every source file gets this time, older than any output a stage writes.
SOURCE_TIME = 946684800
STATE_MANIFEST = 'crescent-state.json'
APP = 'Crescent Browser.app'
DEVELOPMENT_ID = 'com.crescentbrowser.macos.dev'
PRODUCTION_ID = 'com.crescentbrowser.macos'
BRANDING = 'chrome/app/theme/chromium/BRANDING'
APP_PLIST = 'chrome/app/app-Info.plist'
# The app's data is in ~/Library/Application Support/<CrProductDirName>. `Crescent` belongs to releases alone, whose installs hold
# real data there; patch 0002 sets `Crescent Dev` for raw development builds (a tree patched by the older patch says `Crescent`,
# which is still accepted), and a test build made here keeps its data apart in `Crescent CI Test`.
DATA_DIRECTORY = 'Crescent'
DEVELOPMENT_DATA_DIRECTORY = 'Crescent Dev'
TEST_DATA_DIRECTORY = 'Crescent CI Test'
IDENTITY = 'Developer ID Application: Minyu Gao (RKS6P2346W)'
MIN_XCODE = 27  # the pinned Chromium was built and tested here with Xcode 27 (the macOS 27 SDK)

PLATFORMS = {
    'macos': {'system': 'Darwin', 'cpu': 'arm64', 'targets': ['chrome'], 'gn': 'buildtools/mac/gn', 'pgo': 'mac-arm',
              'v8_pgo': 'x64.profile'},
    'windows': {'system': 'Windows', 'cpu': 'x64', 'targets': ['chrome', 'mini_installer'], 'gn': 'buildtools/win/gn.exe',
                'pgo': 'win64', 'v8_pgo': 'x64-rl.profile'},
    'linux': {'system': 'Linux', 'cpu': 'x64', 'targets': ['chrome'], 'gn': 'buildtools/linux64/gn', 'pgo': 'linux',
              'v8_pgo': 'x64.profile'},
}
# An official build also optimizes V8's builtins with a profile from here (v8/BUILD.gn: 64-bit targets use the x64 one,
# with the -rl variant when the host is Windows). Both kinds of profile come from the hooks `checkout_pgo_profiles` turns on.
V8_PGO_DIRECTORY = 'v8/tools/builtins-pgo/profiles'
# The browser's profile carries the SHA-1 of its contents in its name (chrome-<target>-<branch>-<time>-<that SHA-1>-<another
# SHA-1>.profdata), and the name is in the pinned checkout (chrome/build/<target>.pgo.txt): what was downloaded is held to it.
BROWSER_PROFILE = re.compile(r'chrome-[a-z0-9-]+-[0-9]+-([0-9a-f]{40})-[0-9a-f]{40}\.profdata')
# Mac-only keys of the production preset: other platforms' GN would warn that they are unused.
MAC_ONLY_ARGS = ('use_system_xcode', 'mac_min_system_version')

# What the Linux packaging job puts in the AppImage, from the output folder. The SUID sandbox helper is left out on
# purpose: an AppImage cannot be setuid, and Chromium then uses its namespace sandbox.
LINUX_REQUIRED = ('chrome', 'chrome_crashpad_handler', 'icudtl.dat', 'resources.pak', 'chrome_100_percent.pak',
                  'chrome_200_percent.pak', 'v8_context_snapshot.bin', 'locales')
LINUX_OPTIONAL = ('libEGL.so', 'libGLESv2.so', 'libvk_swiftshader.so', 'vk_swiftshader_icd.json', 'libvulkan.so.1',
                  'libqt5_shim.so', 'libqt6_shim.so', 'MEIPreload', 'PrivacySandboxAttestationsPreloaded')
LINUX_ICON = 'chrome/app/theme/chromium/product_logo_256.png'
# The release version, next to the program: what macOS has in its Info.plist (the browser's post-update hook compares it).
LINUX_VERSION_FILE = 'crescent-version'

# The Windows SDK the pinned Chromium asks for (SDK_VERSION in build/vs_toolchain.py), which GitHub's image does not have: Microsoft's own
# installer, by its SHA-256 (also in winget as Microsoft.WindowsSDK.10.0.28000). It fetches the parts it installs itself and checks their signatures.
WINDOWS_SDK = {
    'version': '10.0.28000.0',
    'url': 'https://download.microsoft.com/download/1212c40d-4d67-46b9-a835-3dd8e9bbfcc4/KIT_BUNDLE_WINDOWSSDK_MEDIACREATION/winsdksetup.exe',
    'sha256': '4ba2dc07efb5e4804b37c3cf115bdec0d11aa2afd178004dcf8501ccaf74c6d3',
}
WINDOWS_KITS = Path(r'C:\Program Files (x86)\Windows Kits\10')
WINDOWS_SDK_FILES = ('Include/{version}/um/Windows.h', 'Lib/{version}/um/x64/kernel32.lib', 'bin/{version}/x64/rc.exe', 'Debuggers/x64/dbghelp.dll')

# What makes a Windows build a release. Patch 0020 gives every build the development names and class IDs; only a release gets these, as
# only a release gets the production bundle identifier on macOS. They are permanent: an installed Crescent finds its data
# (%LOCALAPPDATA%\Crescent\User Data), its shortcuts and its registry entries by them (docs/identifiers.md).
# - For the person's account only: the class IDs of the elevation and tracing services are still Chromium's own, and only an install for
#   the whole computer registers them.
# - Not to be made the default browser yet: the program is called chrome.exe, and Windows registers a browser by that name.
# What the release tools write beside chrome.dll, in the folder of the version, as patch 0020's chrome.release packs them: the release (BrowserVersion() in
# config_service.cc) and its update build number (crescent/updater). No other build has these files.
WINDOWS_VERSION_FILE = 'crescent-version'
WINDOWS_BUILD_FILE = 'crescent-update-build'
WINDOWS_RELEASE_IDENTITY = {
    'chrome/install_static/chromium_install_modes.h': (
        ('kProductPathName[] = L"Crescent Dev";', 'kProductPathName[] = L"Crescent";'),
        ('.base_app_name = L"Crescent Dev",', '.base_app_name = L"Crescent",'),
        ('L"CrescentBrowser.Dev"', 'L"CrescentBrowser.Crescent"'),
        ('L"CrescDevHTM"', 'L"CrescentHTM"'),
        ('L"Crescent Dev HTML Document"', 'L"Crescent HTML Document"'),
        ('.direct_launch_url_scheme = "crescent-dev",', '.direct_launch_url_scheme = "crescent",'),
        ('L"CrescDevPDF"', 'L"CrescentPDF"'),
        ('L"Crescent Dev PDF Document"', 'L"Crescent PDF Document"'),
        ('L"{A406DFD3-145F-415E-8472-C5F0F4EC2D05}"', 'L"{AA58E5D5-FE9E-4EA2-9E7B-F51CE95B8EEE}"'),
        ('0xEA2757CB,', '0xA3D4BA97,'),
        ('0xE549,', '0x25BC,'),
        ('0x48CC,', '0x4571,'),
        ('{0x9F, 0x99, 0xDC, 0x58, 0xDF, 0x43, 0xBE,', '{0xA7, 0x5D, 0x9B, 0xF4, 0x3B, 0x4E, 0xA3,'),
        ('0x13}},  // Toast Activator CLSID.', '0xD8}},  // Toast Activator CLSID.'),
        ('.supports_system_level = true,', '.supports_system_level = false,'),
        ('L"S-1-15-2-663587598-3206889671-1926397124-919317384-"', 'L"S-1-15-2-1866758423-816038013-1543285081-2950929644-"'),
        ('L"126468344-"', 'L"3620330861-"'),
        ('L"4206305677-"', 'L"767361426-"'),
    ),
    'chrome/installer/setup/uninstall.cc': (('L"CrescDevExt"', 'L"CrescentExt"'),),
    'chrome/browser/default_browser/default_browser_manager.cc': (('u"CrescDevHTM"', 'u"CrescentHTM"'),),
    'components/policy/tools/generate_policy_source.py': (("Policies\\\\\\\\Crescent Dev'", "Policies\\\\\\\\Crescent'"),),
}

# Preinstalled software a Chromium build does not use, removed to make room. Missing paths are skipped.
CLEANUP = {
    'linux': ['/usr/share/dotnet', '/usr/local/lib/android', '/opt/ghc', '/usr/local/.ghcup', '/opt/hostedtoolcache/CodeQL',
              '/usr/local/share/boost', '/usr/share/swift', '/usr/local/share/powershell', '/usr/local/share/chromium',
              '/opt/microsoft', '/opt/google'],
    'macos': ['~/Library/Android', '~/.dotnet', '/usr/local/share/dotnet', '~/Library/Developer/CoreSimulator/Caches'],
    'windows': [],
}


class BuildError(Exception):
    pass


def log(message):
    print(message, flush=True)


def run(command, **kwargs):
    log('+ ' + ' '.join(str(part) for part in command))
    result = subprocess.run([str(part) for part in command], **kwargs)
    if result.returncode:
        raise BuildError(f'{Path(str(command[0])).name} failed with exit status {result.returncode}.')
    return result


def output(command, **kwargs):
    return subprocess.run([str(part) for part in command], check=True, capture_output=True, text=True, **kwargs).stdout.strip()


def set_output(name, value):
    path = os.environ.get('GITHUB_OUTPUT')
    if path:
        with open(path, 'a', encoding='utf-8') as stream:
            stream.write(f'{name}={value}\n')
    log(f'{name}={value}')


def set_env(name, value):
    """Set a variable for the job's later steps."""
    path = os.environ.get('GITHUB_ENV')
    if path:
        with open(path, 'a', encoding='utf-8') as stream:
            stream.write(f'{name}={value}\n')


def load_pin(path=PIN):
    pin = json.loads(Path(path).read_text(encoding='utf-8'))
    for name in ('revision', 'depotToolsRevision'):
        if not re.fullmatch(r'[0-9a-f]{40}', pin.get(name, '')):
            raise BuildError(f'tools/chromium-target.json: {name} must be a full 40-character commit.')
    return pin


def require_platform(name):
    if name not in PLATFORMS:
        raise BuildError(f'Unknown platform {name!r}: expected one of {", ".join(PLATFORMS)}.')
    return PLATFORMS[name]


def require_runner(name, system=None):
    """The machine-changing steps run only on a throwaway GitHub Actions runner of the platform they build: a GitHub-hosted
    one, or one of Blacksmith's, which register as self-hosted and are known by the label the job asked for. They delete
    software and change settings: any other self-hosted runner is somebody's machine, so it is refused, and so is a runner
    that does not say what it is."""
    if os.environ.get('GITHUB_ACTIONS') != 'true':
        raise BuildError('This step deletes preinstalled software or writes a Chromium checkout under .cache; '
                         'it runs only on a GitHub Actions runner (GITHUB_ACTIONS=true).')
    environment = os.environ.get('RUNNER_ENVIRONMENT')
    blacksmith = environment == 'self-hosted' and os.environ.get('CRESCENT_RUNNER_LABEL', '').startswith('blacksmith-')
    if environment != 'github-hosted' and not blacksmith:
        raise BuildError('This step deletes preinstalled software or writes a Chromium checkout under .cache; it runs only '
                         'on a GitHub-hosted GitHub Actions runner (RUNNER_ENVIRONMENT=github-hosted) or a '
                         'Blacksmith one, not '
                         + (repr(environment) if environment is not None else 'one that does not say') + '.')
    expected = require_platform(name)['system']
    actual = system or host.system()
    if actual != expected:
        raise BuildError(f'{name} builds on a {expected} runner; this one is {actual}. There are no cross builds.')


def release_args(name, release=False, preset_text=None):
    """The args.gn of a stage: the production preset, without the import smoke tests (a release does not ship them),
    without mac-only keys elsewhere, with the platform's CPU. `release` is not an argument: the identity is in BRANDING."""
    spec = require_platform(name)
    text = PRESET.read_text(encoding='utf-8') if preset_text is None else preset_text
    values = check_args_preset.parse(text, PRESET.name)
    if 'target_cpu' in values or 'target_os' in values:
        raise BuildError('The production preset must not set target_cpu or target_os: the platform chooses them.')
    values.pop('root_extra_deps', None)
    if name != 'macos':
        for key in MAC_ONLY_ARGS:
            values.pop(key, None)
    values['target_cpu'] = f'"{spec["cpu"]}"'
    lines = [f'# Crescent {"release" if release else "test"} build for {name} (tools/release/ci_build.py).']
    lines += [f'{key} = {value}' for key, value in values.items()]
    return '\n'.join(lines) + '\n'


def branding_text(text, release):
    """BRANDING with the bundle identifier of a release (production) or of a test build (the development one)."""
    wanted = PRODUCTION_ID if release else DEVELOPMENT_ID
    found = re.findall(r'^MAC_BUNDLE_ID=(.*)$', text, re.M)
    if len(found) != 1 or found[0] not in (DEVELOPMENT_ID, PRODUCTION_ID):
        raise BuildError(f'{BRANDING} must set MAC_BUNDLE_ID once, to {DEVELOPMENT_ID} (patch 0002); found {found}.')
    return re.sub(r'^MAC_BUNDLE_ID=.*$', 'MAC_BUNDLE_ID=' + wanted, text, flags=re.M)


def app_plist_text(text, release):
    """chrome/app/app-Info.plist with the data directory of a release or of a test build."""
    entry = re.compile(r'(<key>CrProductDirName</key>\s*<string>)([^<]*)(</string>)')
    found = [match.group(2) for match in entry.finditer(text)]
    if len(found) != 1 or found[0] not in (DEVELOPMENT_DATA_DIRECTORY, DATA_DIRECTORY, TEST_DATA_DIRECTORY):
        raise BuildError(f'{APP_PLIST} must set CrProductDirName once, to {DEVELOPMENT_DATA_DIRECTORY} (patch 0002); found {found}.')
    wanted = DATA_DIRECTORY if release else TEST_DATA_DIRECTORY
    return entry.sub(lambda match: match.group(1) + wanted + match.group(3), text)


def windows_identity_text(name, text):
    """A source file of WINDOWS_RELEASE_IDENTITY, patched with the development names, with a release's. Each is there exactly once:
    a name that moved upstream stops the release instead of staying a development one."""
    for development, release in WINDOWS_RELEASE_IDENTITY[name]:
        if text.count(development) != 1:
            raise BuildError(f'{name} must hold {development!r} once (patch 0020); found {text.count(development)}.')
        text = text.replace(development, release)
    return text


def missing_sdk_files(kits, version):
    return [name for name in (item.format(version=version) for item in WINDOWS_SDK_FILES) if not (Path(kits) / name).is_file()]


def ensure_windows_sdk(source, kits=WINDOWS_KITS):
    """Install the SDK the pinned Chromium names, unless the machine has it, with the debugging tools the build copies files from."""
    toolchain = (Path(source) / 'build/vs_toolchain.py').read_text(encoding='utf-8')
    wanted = re.search(r"^SDK_VERSION = '([0-9.]+)'$", toolchain, re.M)
    if not wanted or wanted.group(1) != WINDOWS_SDK['version']:
        raise BuildError(f'build/vs_toolchain.py asks for Windows SDK {wanted.group(1) if wanted else "?"}, and ci_build.py installs '
                         f'{WINDOWS_SDK["version"]}: update WINDOWS_SDK.')
    version = WINDOWS_SDK['version']
    if not missing_sdk_files(kits, version):
        log(f'Windows SDK {version} is there.')
        return
    installer = CACHE / 'winsdksetup.exe'
    urllib.request.urlretrieve(WINDOWS_SDK['url'], installer)
    found = file_digest(installer, 'sha256')
    if found != WINDOWS_SDK['sha256']:
        raise BuildError(f'The Windows SDK installer has SHA-256 {found}, not the pinned one.')
    log(f'Installing Windows SDK {version}.')
    code = subprocess.run([str(installer), '/features', '+', '/quiet', '/norestart', '/ceip', 'off'], timeout=3600).returncode
    missing = missing_sdk_files(kits, version)
    if code not in (0, 3010) or missing:  # 3010: done, a restart is asked for
        raise BuildError(f'The Windows SDK installer ended with {code}; missing: {", ".join(missing) or "nothing"}.')


def state_manifest(name, stage, release, args_text, revision, commit):
    return {'platform': name, 'stage': stage, 'release': bool(release), 'chromiumRevision': revision,
            'sourceCommit': commit, 'argsSha256': hashlib.sha256(args_text.encode()).hexdigest()}


def normalize_times(root, exclude=(), when=SOURCE_TIME):
    """Give every file under root (not following links, skipping .git and `exclude`) the time `when`. Returns the count."""
    skip = {os.path.normcase(os.path.abspath(path)) for path in exclude}
    links = os.utime in os.supports_follow_symlinks
    count, stack = 0, [os.path.abspath(root)]
    while stack:
        with os.scandir(stack.pop()) as entries:
            for entry in entries:
                if entry.is_dir(follow_symlinks=False):
                    if entry.name != '.git' and os.path.normcase(entry.path) not in skip:
                        stack.append(entry.path)
                    continue
                try:
                    if entry.is_symlink():
                        if not links:
                            continue
                        os.utime(entry.path, (when, when), follow_symlinks=False)
                    else:
                        os.utime(entry.path, (when, when))
                except PermissionError:
                    os.chmod(entry.path, 0o644 | os.stat(entry.path).st_mode)
                    os.utime(entry.path, (when, when))
                count += 1
    return count


def exact_time(path):
    """A tarfile filter that stores the entry's time to the nanosecond. Left to itself, tarfile writes it from a float,
    which near today is only good to about a quarter of a microsecond."""
    ns = os.lstat(path).st_mtime_ns

    def keep(member):
        member.pax_headers = {**member.pax_headers, 'mtime': f'{ns // 10**9}.{ns % 10**9:09d}'}
        return member

    return keep


def stored_time_ns(member):
    seconds, _, fraction = member.pax_headers['mtime'].partition('.')
    return int(seconds) * 10**9 + int(fraction.ljust(9, '0')[:9])


def pack_state(out, file, manifest, consume=False):
    """Archive the output folder `out` as `out/...` (PAX, with every time to the nanosecond), the manifest first.
    `consume` deletes each regular file once it is in the archive, so packing needs no extra disk."""
    out, file = Path(out), Path(file)
    file.parent.mkdir(parents=True, exist_ok=True)
    data = json.dumps(manifest, sort_keys=True).encode()
    count = 0
    with tarfile.open(file, 'w', format=tarfile.PAX_FORMAT) as tar:
        info = tarfile.TarInfo(STATE_MANIFEST)
        info.size, info.mtime = len(data), int(time.time())
        tar.addfile(info, io.BytesIO(data))
        for directory, dirs, files in os.walk(out):
            dirs.sort()
            base = Path(directory)
            for name in list(dirs):
                path = base / name
                tar.add(path, arcname='out/' + path.relative_to(out).as_posix(), recursive=False, filter=exact_time(path))
                if path.is_symlink():
                    dirs.remove(name)  # a link to a folder is kept as the link
            for name in sorted(files):
                path = base / name
                tar.add(path, arcname='out/' + path.relative_to(out).as_posix(), recursive=False, filter=exact_time(path))
                count += 1
                if consume and not path.is_symlink():
                    path.unlink()
    return count


def read_state_manifest(file):
    with tarfile.open(file) as tar:
        first = tar.next()
        if first is None or first.name != STATE_MANIFEST or not first.isfile():
            raise BuildError(f'{file} is not a stage archive: it does not start with {STATE_MANIFEST}.')
        return json.load(tar.extractfile(first))


def unpack_state(file, out, expected, developer=None):
    """Restore `out` from an archive whose manifest equals `expected` (same platform, revision, commit, settings, stage).
    `developer` is the selected Xcode's developer folder (macOS): the only absolute links the archive may hold are the
    build's own links into it (is_sdk_link); with none, it may hold no absolute link at all."""
    file, out = Path(file), Path(out)
    manifest = read_state_manifest(file)
    if manifest != expected:
        differing = sorted(k for k in set(manifest) | set(expected) if manifest.get(k) != expected.get(k))
        raise BuildError(f'The stage archive was made for a different build ({", ".join(differing)} differ); '
                         'start the release again instead of mixing builds.')
    if out.exists() and any(out.iterdir()):
        raise BuildError(f'{out} is not empty; a stage restores into a fresh checkout.')
    with tarfile.open(file) as tar:
        members = []
        for member in tar.getmembers():
            if member.name == STATE_MANIFEST:
                continue
            if not (member.name == 'out' or member.name.startswith('out/')):
                raise BuildError(f'Unexpected entry in the stage archive: {member.name}')
            check_link(member, developer)
            members.append(member)
        if not hasattr(tarfile, 'tar_filter'):
            raise BuildError('This Python cannot filter what an archive extracts (no tarfile.tar_filter), so nothing is '
                             'restored: use Python 3.12 or later.')
        check_nothing_below_a_link(members)
        out.parent.mkdir(parents=True, exist_ok=True)
        staging = out.parent / ('.' + out.name + '.restoring')
        if staging.exists():
            shutil.rmtree(staging)
        # Folders and files first, so nothing is written while there is a link to go through; then the symbolic links; then
        # the hard links, each checked against what is really there when its turn comes.
        ordered = sorted(members, key=lambda member: 2 if member.islnk() else 1 if member.issym() else 0)
        try:
            tar.extractall(staging, members=ordered, filter=restore_filter)
            check_restored_links(staging / 'out', developer)
        except BaseException:
            shutil.rmtree(staging, ignore_errors=True)
            raise
        # extractall sets times from a float too: set each one exactly. Ninja treats the headers it recorded for a compile
        # as stale when the object is even a nanosecond newer than the record, and compiles it again.
        for member in members:
            if not (member.issym() or member.islnk()):
                ns = stored_time_ns(member)
                os.utime(staging / member.name, ns=(ns, ns))
    if out.exists():
        out.rmdir()
    (staging / 'out').rename(out)
    staging.rmdir()
    return len(members)


def sdk_link_target(name, developer):
    """Where the build's own link `name` (in out/sdk/xcode_links) leads when GN made it for the Xcode whose developer folder
    is `developer`, or None for a name it never makes. build/config/apple/sdk_info.py makes three: the platform, the SDK
    (versioned, or the plain MacOSX.sdk) inside it, and the default toolchain."""
    developer = Path(developer).as_posix()
    if name == 'MacOSX.platform':
        return f'{developer}/Platforms/MacOSX.platform'
    if re.fullmatch(r'MacOSX(?:[0-9]+(?:\.[0-9]+){0,2})?\.sdk', name):
        return f'{developer}/Platforms/MacOSX.platform/Developer/SDKs/{name}'
    if name == 'XcodeDefault.xctoolchain':
        return f'{developer}/Toolchains/XcodeDefault.xctoolchain'
    return None


def is_sdk_link(parts, target, developer):
    """One of the build's own links into the selected Xcode (`developer`, its Contents/Developer folder): out/sdk/xcode_links/
    <name>, whose target is exactly the place GN makes that name lead to in that Xcode (sdk_link_target). Anything else
    under /Applications, another Xcode, any other name or depth, or no selected Xcode at all, is not one. `parts` are the
    link's path below out/."""
    if developer is None or len(parts) != 3 or parts[:2] != ['sdk', 'xcode_links']:
        return False
    return target == sdk_link_target(parts[2], developer)


def check_link(member, developer=None):
    """The first check of a link in a stage archive, on its text alone: it names nothing outside out/, apart from the
    build's own links into the selected Xcode (`developer`, see is_sdk_link). Text cannot prove where a link leads (see
    check_restored_links)."""
    if not (member.issym() or member.islnk()):
        return
    # Windows link targets may use backslashes or a drive letter: read them the same way as POSIX ones.
    target = member.linkname.replace('\\', '/')
    if re.match(r'^[A-Za-z]:', target):
        raise BuildError(f'The stage archive links {member.name} to the absolute path {member.linkname}.')
    if member.issym() and target.startswith('/'):
        if is_sdk_link(member.name.split('/')[1:], target, developer):
            return
        raise BuildError(f'The stage archive links {member.name} to the absolute path {target}.')
    base = posixpath.dirname(member.name) if member.issym() else ''
    resolved = posixpath.normpath(posixpath.join(base, target))
    if not (resolved == 'out' or resolved.startswith('out/')):
        raise BuildError(f'The stage archive links {member.name} outside the output folder ({target}).')


def entry_parts(name):
    """The path of an archive entry, or of a hard link's target, as its parts. A stage archive names everything plainly,
    from out/ down: a `.`, `..` or empty part is refused."""
    parts = name.split('/')
    if parts[0] != 'out' or any(part in ('', '.', '..') for part in parts) or (os.name == 'nt' and '\\' in name):
        raise BuildError(f'Unexpected entry in the stage archive: {name}')
    return parts


def check_nothing_below_a_link(members):
    """pack_state keeps a link to a folder as the link and archives nothing under it."""
    links = {member.name for member in members if member.issym()}
    for member in members:
        parts = member.name.split('/')
        if any('/'.join(parts[:end]) in links for end in range(1, len(parts))):
            raise BuildError(f'The stage archive puts {member.name} below a link.')


def link_mode(path):
    """The file type of `path` itself (no link followed), or None when there is nothing there. Any other failure to look
    is raised: a path that cannot be examined is not known to be harmless."""
    try:
        return os.lstat(path).st_mode
    except (FileNotFoundError, NotADirectoryError):
        return None


def is_link(path):
    mode = link_mode(path)
    return mode is not None and stat.S_ISLNK(mode)


def restore_filter(member, destination):
    """What unpack_state extracts: tarfile's `tar` filter, and then, looking at the folder as it is at this moment, no
    entry is made through a link and a hard link names an ordinary file of this restore that no link leads to."""
    safe = tarfile.tar_filter(member, destination)
    parts = entry_parts(member.name)
    for end in range(1, len(parts)):
        if is_link(os.path.join(destination, *parts[:end])):
            raise BuildError(f'The stage archive puts {member.name} below a link.')
    if member.islnk():
        target = entry_parts(member.linkname)
        mode = None
        for end in range(1, len(target) + 1):
            mode = link_mode(os.path.join(destination, *target[:end]))
            if mode is None or stat.S_ISLNK(mode):
                break
        if mode is None or not stat.S_ISREG(mode):
            raise BuildError(f'The stage archive hard-links {member.name} to {member.linkname}, which is not an ordinary '
                             'file inside the output folder.')
    return safe


def leads_inside(root, parts, target, hops=40):
    """Whether `target`, read by a link in the folder `parts` below `root`, stays inside `root` as the file system
    follows it: a link on the way is followed first, and a later `..` starts from where that one leads. So `b/../..`
    leaves the folder when `b` points at the folder itself, although its text does not."""
    here, pending, followed = list(parts), target.split('/')[::-1], 0
    while pending:
        part = pending.pop()
        if part in ('', '.'):
            continue
        if part == '..':
            if not here:
                return False
            here.pop()
            continue
        path = os.path.join(root, *here, part)
        if not is_link(path):
            here.append(part)
            continue
        followed += 1
        onward = os.readlink(path)
        if os.name == 'nt':
            onward = onward.replace('\\', '/')
        if followed > hops or onward.startswith('/') or re.match(r'^[A-Za-z]:', onward):
            return False  # too long a chain (or a circle), or out to an absolute path, an SDK link's included
        pending += onward.split('/')[::-1]
    return True


def check_restored_links(root, developer=None):
    """Every link in the restored output folder `root` leads somewhere inside it (the build's own links into the selected
    Xcode `developer` apart, see is_sdk_link). Anything else could make the next stage's Ninja write outside the output
    folder."""
    mode = link_mode(root)
    if mode is None or not stat.S_ISDIR(mode):
        raise BuildError('The stage archive does not restore an output folder: out/ must be a folder.')

    def fail(error):
        raise error

    for directory, folders, files in os.walk(root, onerror=fail):
        parts = list(Path(directory).relative_to(root).parts)
        for name in folders + files:
            path = os.path.join(directory, name)
            if not is_link(path):
                continue
            target = os.readlink(path)
            if os.name == 'nt':
                target = target.replace('\\', '/')
            if is_sdk_link(parts + [name], target, developer):
                continue
            if target.startswith('/') or re.match(r'^[A-Za-z]:', target) or not leads_inside(root, parts, target):
                raise BuildError(f'The stage archive links out/{"/".join(parts + [name])} outside the output folder '
                                 f'({target}).')


def interrupt(process):
    if os.name == 'nt':
        process.send_signal(signal.CTRL_BREAK_EVENT)
    else:
        os.killpg(process.pid, signal.SIGINT)


def kill(process):
    if os.name == 'nt':
        subprocess.run(['taskkill', '/T', '/F', '/PID', str(process.pid)], capture_output=True)
    else:
        os.killpg(process.pid, signal.SIGKILL)
    process.wait()


def run_until(command, stop_at, cwd=None, env=None, grace=600, poll=5.0, free_path=None, floor=3 * GIB, clock=time.time,
              stop=None):
    """Run `command` (Ninja) until it exits or `stop_at` passes; then interrupt it (Ctrl-C, which Ninja finishes cleanly:
    it records what completed and removes half-written outputs) and wait up to `grace` seconds. 'done' when it finished,
    'interrupted' when stopped for time. A failure, or a disk below `floor`, raises. So does a Ninja that had to be killed
    (or could not be sent Ctrl-C): a killed command can leave a half-written output with a new time, which the next stage
    would take as built, so that output folder is never handed on."""
    stop = stop or interrupt
    kwargs = {'creationflags': subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == 'nt' else {'start_new_session': True}
    process = subprocess.Popen([str(part) for part in command], cwd=cwd, env=env, **kwargs)
    reason, deadline = None, None
    while True:
        try:
            process.wait(timeout=poll)
            break
        except subprocess.TimeoutExpired:
            pass
        if reason is None:
            if clock() >= stop_at:
                reason = 'time'
            elif free_path is not None and shutil.disk_usage(free_path).free < floor:
                reason = 'disk'
            if reason:
                log(f'Stopping Ninja ({"time budget spent" if reason == "time" else "disk almost full"}).')
                try:
                    stop(process)
                except OSError as error:  # on Windows, Ctrl-Break needs a console the job may not have
                    kill(process)
                    raise BuildError(f'Could not stop Ninja cleanly ({error}); it was killed, and this stage\'s output '
                                     'cannot be handed on. Use a runner that finishes the build in one stage.')
                deadline = clock() + grace
        elif clock() >= deadline:
            kill(process)
            raise BuildError(f'Ninja did not stop within {grace:.0f} s and was killed, so this stage\'s output folder cannot '
                             'be trusted. "Re-run failed jobs" starts the stage again from the previous stage\'s output.')
    code = process.returncode
    if code == 0:
        return 'done'
    if reason == 'time':
        return 'interrupted'
    if reason == 'disk':
        raise BuildError(f'Stopped with less than {floor / GIB:.0f} GiB free: use a runner with more disk.')
    raise BuildError(f'Ninja failed with exit status {code}.')


# A pre-release Xcode, by the name the runner images give it (Xcode_27.3_Release_Candidate.app, Xcode_28.0_beta_2.app).
# Releases are built with a released Xcode: the image of 2026-12-16 added Xcode 27.3 Release Candidate, which has no
# Metal toolchain, and the newest-first choice took it over the released 27.2.
PRERELEASE_XCODE = re.compile(r'beta|release[_ ]candidate|(^|[_ ])rc\d*($|[_ .])', re.IGNORECASE)


def select_xcode(applications=Path('/Applications'), minimum=MIN_XCODE):
    """The newest installed released Xcode (as /Applications/Xcode*.app/Contents/Developer) whose major version is
    `minimum` or more. Betas and release candidates are never chosen."""
    if os.environ.get('DEVELOPER_DIR'):
        return Path(os.environ['DEVELOPER_DIR'])
    found = []
    for app in Path(applications).glob('Xcode*.app'):
        if app.is_symlink() or PRERELEASE_XCODE.search(app.stem):
            continue
        try:
            version = plistlib.loads((app / 'Contents/version.plist').read_bytes())['CFBundleShortVersionString']
        except (OSError, KeyError, plistlib.InvalidFileException):
            continue
        parts = tuple(int(p) for p in re.findall(r'\d+', version)[:3])
        if parts and parts[0] >= minimum:
            found.append((parts, app))
    if not found:
        raise BuildError(f'No released Xcode {minimum} or later under {applications}. Pick a newer runner image (RELEASE_RUNNER_MACOS).')
    return max(found)[1] / 'Contents/Developer'


def xcode_id(developer):
    """Which Xcode `developer` belongs to, in one line a later stage can ask for: the app's path and its build."""
    app = Path(developer).parents[1]
    return f'{app.as_posix()}@{plistlib.loads((app / "Contents/version.plist").read_bytes())["ProductBuildVersion"]}'


def same_xcode(wanted):
    """The developer folder of the Xcode an earlier stage built with (`xcode_id`). The restored output folder names that
    Xcode's path and SDK in its build files, so no other one can continue it."""
    developer = Path(wanted.rpartition('@')[0]) / 'Contents/Developer'
    try:
        found = xcode_id(developer)
    except (OSError, KeyError, plistlib.InvalidFileException):
        found = None
    if found != wanted:
        raise BuildError(f'The earlier stages built with the Xcode {wanted}, which this runner image does not have '
                         '(GitHub updated the image between stages). Start the release again.')
    return developer


def depot_tool(name, system=None):
    return DEPOT / (name + '.bat' if (system or host.system()) == 'Windows' else name)


def build_env(name):
    env = dict(os.environ)
    env['PATH'] = str(DEPOT) + os.pathsep + env.get('PATH', '')
    env.update(DEPOT_TOOLS_UPDATE='0', DEPOT_TOOLS_METRICS='0', DEPOT_TOOLS_COLLECT_METRICS='0', PYTHONUNBUFFERED='1')
    env.pop('GIT_CACHE_PATH', None)
    if name == 'windows':
        env.update(DEPOT_TOOLS_WIN_TOOLCHAIN='0')
    if name == 'macos':
        env['DEVELOPER_DIR'] = str(select_xcode())
    return env


def gclient_spec(pin):
    solution = {'name': 'src', 'url': pin['repository'], 'managed': False, 'custom_deps': {},
                'custom_vars': {'checkout_configuration': 'small', 'checkout_pgo_profiles': True,
                                'skip_wpr_archives_download': True}}
    return 'solutions = ' + repr([solution]) + '\ntarget_os = []\ncache_dir = None\n'


def missing_pgo_profiles(name, source):
    """The PGO profiles an official build reads that are not in the checkout: the browser's, named in
    chrome/build/<platform>.pgo.txt, and V8's builtins profile. Empty when both are there."""
    source = Path(source)
    missing = []
    pointer = source / 'chrome/build' / (PLATFORMS[name]['pgo'] + '.pgo.txt')
    profile = pointer.read_text(encoding='utf-8').strip() if pointer.is_file() else ''
    if not profile or not (source / 'chrome/build/pgo_profiles' / profile).is_file():
        missing.append('chrome/build/pgo_profiles/' + (profile or f'(named in {pointer.name})'))
    v8_profile = V8_PGO_DIRECTORY + '/' + PLATFORMS[name]['v8_pgo']
    if not (source / v8_profile).is_file():
        missing.append(v8_profile)
    return missing


def file_digest(path, algorithm):
    digest = hashlib.new(algorithm)
    with open(path, 'rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def pgo_digests(name, source):
    """{path under src: SHA-256} of the two PGO profiles of an official build. Raises BuildError for a missing one, or a
    browser profile that is not the file the checkout names. Nothing pinned names the contents of V8's builtins profile:
    its digest only holds the stages of one build to the same bytes."""
    missing = missing_pgo_profiles(name, source)
    if missing:
        raise BuildError('An official build needs its PGO profiles: missing ' + ', '.join(missing))
    source = Path(source)
    pointer = 'chrome/build/' + PLATFORMS[name]['pgo'] + '.pgo.txt'
    profile = (source / pointer).read_text(encoding='utf-8').strip()
    named = BROWSER_PROFILE.fullmatch(profile)
    if not named:
        raise BuildError(f'{pointer} names {profile!r}, which does not carry a SHA-1 where Chromium profile names do, so '
                         'the download cannot be checked.')
    browser = 'chrome/build/pgo_profiles/' + profile
    if file_digest(source / browser, 'sha1') != named[1]:
        raise BuildError(f'{browser} is not the file {pointer} names: its SHA-1 differs.')
    v8_profile = V8_PGO_DIRECTORY + '/' + PLATFORMS[name]['v8_pgo']
    return {path: file_digest(source / path, 'sha256') for path in (browser, v8_profile)}


def free_gib(path):
    return shutil.disk_usage(path).free / GIB


def command_free_disk(args):
    require_runner(args.platform)
    if args.platform == 'linux':
        # The runner's second disk (/mnt) is usually larger than the free part of the first: build there.
        mnt = Path('/mnt')
        if not CACHE.exists() and mnt.is_dir() and shutil.disk_usage(mnt).free > shutil.disk_usage(ROOT).free:
            target = mnt / 'crescent-cache'
            run(['sudo', 'mkdir', '-p', target])
            run(['sudo', 'chown', f'{os.getuid()}:{os.getgid()}', target])
            CACHE.symlink_to(target, target_is_directory=True)
    if args.platform == 'macos':
        # Keep the build's Xcode (the newest, or on a later stage the one the first stage chose), make it the system's,
        # and remove the other versions (10+ GB each).
        developer = same_xcode(args.xcode) if args.xcode else select_xcode()
        set_output('xcode', xcode_id(developer))
        set_env('DEVELOPER_DIR', developer)  # what the later steps build with (select_xcode)
        keep = developer.parents[1]
        run(['sudo', 'xcode-select', '--switch', developer])
        for app in Path('/Applications').glob('Xcode*.app'):
            if not app.is_symlink() and app.resolve() != keep.resolve():
                run(['sudo', 'rm', '-rf', app])
    for path in CLEANUP[args.platform]:
        path = Path(os.path.expanduser(path))
        if path.exists():
            run((['sudo'] if os.name != 'nt' else []) + ['rm', '-rf', path])
    if args.platform == 'linux':
        subprocess.run(['sudo', 'docker', 'image', 'prune', '--all', '--force'], capture_output=True)
    CACHE.mkdir(exist_ok=True)
    if args.platform == 'linux' and os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') < 32 * GIB:
        # A ThinLTO link of the browser can outgrow a small runner's memory; swap is slow but finishes.
        swap = CACHE.resolve().parent / 'crescent.swap'
        if not swap.exists() and free_gib(CACHE) > args.need_gib + 16:
            for command in (['sudo', 'fallocate', '-l', '16G', swap], ['sudo', 'chmod', '600', swap],
                            ['sudo', 'mkswap', swap], ['sudo', 'swapon', swap]):
                if subprocess.run([str(c) for c in command]).returncode:
                    log('Could not add swap; continuing without it.')
                    break
    free = free_gib(CACHE)
    log(f'{free:.1f} GiB free for the build ({CACHE.resolve()}).')
    if free < args.need_gib:
        raise BuildError(f'Need {args.need_gib} GiB free for the checkout and the output folder; there are {free:.1f}. '
                         'Use a runner with a larger disk (RELEASE_RUNNER_* repository variables).')


def ensure_depot_tools(revision, env):
    if not (DEPOT / '.git').is_dir():
        DEPOT.mkdir(parents=True, exist_ok=True)
        run(['git', 'init', '-q'], cwd=DEPOT)
        if subprocess.run(['git', 'fetch', '-q', '--depth', '1', DEPOT_TOOLS_URL, revision], cwd=DEPOT).returncode:
            run(['git', 'fetch', '-q', DEPOT_TOOLS_URL], cwd=DEPOT)  # a server that will not send one commit by its id
        run(['git', 'checkout', '-q', '--detach', revision], cwd=DEPOT)
    actual = output(['git', 'rev-parse', 'HEAD'], cwd=DEPOT)
    if actual != revision:
        raise BuildError(f'depot_tools is at {actual}, not the pinned {revision}.')
    if host.system() == 'Windows':
        run(['cmd', '/c', DEPOT / 'bootstrap' / 'win_tools.bat'], cwd=DEPOT, env=env)


def command_checkout(args):
    require_runner(args.platform)
    pin = load_pin()
    if host.system() == 'Windows':
        for key, value in (('core.longpaths', 'true'), ('core.autocrlf', 'false'), ('core.filemode', 'false')):
            run(['git', 'config', '--global', key, value])
    env = build_env(args.platform)
    ensure_depot_tools(pin['depotToolsRevision'], env)
    CHECKOUT.mkdir(parents=True, exist_ok=True)
    (CHECKOUT / '.gclient').write_text(gclient_spec(pin))
    gclient = depot_tool('gclient')
    run([gclient, 'sync', '--no-history', '--nohooks', '--jobs', '8', '--revision', 'src@' + pin['revision']],
        cwd=CHECKOUT, env=env)
    actual = output(['git', 'rev-parse', 'HEAD'], cwd=SOURCE)
    if actual != pin['revision']:
        raise BuildError(f'The checkout is at {actual}, not the pinned {pin["revision"]}.')
    if args.platform == 'linux':
        run(['sudo', SOURCE / 'build/install-build-deps.sh', '--no-prompt', '--no-syms', '--no-arm', '--no-chromeos-fonts',
             '--no-nacl', '--no-android'], cwd=SOURCE, env=env)
    run([gclient, 'runhooks'], cwd=CHECKOUT, env=env)
    for path, digest in pgo_digests(args.platform, SOURCE).items():
        log(f'PGO profile {path}: sha256 {digest}')
    log(f'{free_gib(CACHE):.1f} GiB free after the checkout.')


def current_manifest(args, stage):
    pin = load_pin()
    commit = output(['git', 'rev-parse', 'HEAD'], cwd=ROOT)
    manifest = state_manifest(args.platform, stage, args.release, release_args(args.platform, args.release), pin['revision'],
                              commit)
    # Every stage downloads the PGO profiles again: objects compiled with different ones must not be mixed.
    manifest['pgoSha256'] = pgo_digests(args.platform, SOURCE)
    return manifest


def command_unpack_state(args):
    require_runner(args.platform)
    # The Xcode the stage builds with (free-disk selected it and put it in DEVELOPER_DIR): the only one the archive's SDK
    # links may lead into. Other platforms have no such links.
    developer = select_xcode() if args.platform == 'macos' else None
    count = unpack_state(args.file, SOURCE / OUT_NAME, current_manifest(args, args.stage), developer)
    Path(args.file).unlink()
    log(f'Restored {count} entries of stage {args.stage}; {free_gib(CACHE):.1f} GiB free.')


def command_prepare(args):
    require_runner(args.platform)
    env = build_env(args.platform)
    if args.platform == 'windows':
        ensure_windows_sdk(SOURCE)
    run([sys.executable, ROOT / 'tools/stage-chromium.py'], env=env)
    run([sys.executable, ROOT / 'tools/apply-chromium-patches.py'], env=env)
    if args.platform == 'macos':
        branding = SOURCE / BRANDING
        branding.write_text(branding_text(branding.read_text(encoding='utf-8'), args.release), encoding='utf-8')
        plist = SOURCE / APP_PLIST
        plist.write_text(app_plist_text(plist.read_text(encoding='utf-8'), args.release), encoding='utf-8')
    out = SOURCE / OUT_NAME
    if args.platform == 'windows' and args.release:
        check_app_version(args.version or '')
        for name in WINDOWS_RELEASE_IDENTITY:
            file = SOURCE / name
            file.write_bytes(windows_identity_text(name, file.read_bytes().decode('utf-8').replace('\r\n', '\n')).encode('utf-8'))
        if not args.update_build or args.update_build < 1:
            raise BuildError('A Windows release needs its update build number (--update-build): the browser compares updates by it.')
        for name, value in ((WINDOWS_VERSION_FILE, args.version), (WINDOWS_BUILD_FILE, str(args.update_build))):
            file = out / name
            if not file.exists():
                out.mkdir(parents=True, exist_ok=True)
                file.write_bytes(value.encode())
            elif file.read_text(encoding='utf-8') != value:
                raise BuildError('The restored output folder was built for another version; start the release again.')
    text = release_args(args.platform, args.release)
    settings = out / 'args.gn'
    if settings.exists():
        if settings.read_text(encoding='utf-8') != text:
            raise BuildError('The restored output folder was configured with other settings; start the release again.')
    else:
        out.mkdir(parents=True, exist_ok=True)
        settings.write_bytes(text.encode())
    log(text)
    missing = missing_pgo_profiles(args.platform, SOURCE)
    if missing:
        raise BuildError('An official build needs its PGO profiles, which the checkout hooks fetch (checkout_pgo_profiles): '
                         'missing ' + ', '.join(missing))
    count = normalize_times(SOURCE, exclude=[SOURCE / 'out'])
    log(f'Gave {count} source files the fixed time {SOURCE_TIME}.')
    if not (out / 'build.ninja').exists():
        run([SOURCE / PLATFORMS[args.platform]['gn'], 'gen', OUT_NAME], cwd=SOURCE, env=env)


def command_build(args):
    require_runner(args.platform)
    ninja = SOURCE / ('third_party/ninja/ninja.exe' if args.platform == 'windows' else 'third_party/ninja/ninja')
    command = [ninja, '-C', OUT_NAME, *PLATFORMS[args.platform]['targets']]
    log(f'Building until {time.strftime("%H:%M:%S", time.gmtime(args.stop_at))} UTC: ' + ' '.join(map(str, command)))
    result = run_until(command, args.stop_at, cwd=SOURCE, env=build_env(args.platform), free_path=CACHE)
    done = result == 'done'
    set_output('done', 'true' if done else 'false')
    if not done and args.last:
        raise BuildError('The last stage ran out of time before the build finished. Use larger runners (RELEASE_RUNNER_*), '
                         'or add stages to .github/workflows/release-chromium.yml.')


def command_pack_state(args):
    require_runner(args.platform)
    count = pack_state(SOURCE / OUT_NAME, args.file, current_manifest(args, args.stage), consume=True)
    log(f'Archived {count} files ({Path(args.file).stat().st_size / GIB:.1f} GiB) for the next stage.')


def check_app_version(version):
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        raise BuildError('The app version is MAJOR.MINOR.PATCH.')


def set_app_version(app, version, update_build=None):
    """Write the release version into the app's own Info.plist (Finder and the release checks read it). Chromium finds its
    framework by the version it was built with, so the framework and helpers keep the Chromium version. `update_build` is the
    release's update-manifest build number: it goes in as CrescentUpdateBuild (an integer), which the in-app updater reads as the
    installed build; the signature on the app covers it."""
    check_app_version(version)
    if update_build is not None and (isinstance(update_build, bool) or not isinstance(update_build, int) or update_build < 1):
        raise BuildError('The update build number is a positive integer.')
    path = Path(app) / 'Contents/Info.plist'
    info = plistlib.loads(path.read_bytes())
    if info.get('CFBundleIdentifier') != PRODUCTION_ID:
        raise BuildError(f'Only a release build ({PRODUCTION_ID}) gets a release version; this app is {info.get("CFBundleIdentifier")}.')
    info['CFBundleShortVersionString'] = version
    if update_build is not None:
        info['CrescentUpdateBuild'] = update_build
    path.write_bytes(plistlib.dumps(info))


def linux_files(out):
    out = Path(out)
    missing = [name for name in LINUX_REQUIRED if not (out / name).exists()]
    if missing:
        raise BuildError('The Linux build is missing ' + ', '.join(missing))
    return [name for name in LINUX_REQUIRED + LINUX_OPTIONAL if (out / name).exists()]


def file_record(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return {'file': Path(path).name, 'size': Path(path).stat().st_size, 'sha256': digest.hexdigest()}


def collect_product(name, out, destination, source=None, version=None, info=None, update_build=None):
    """What the packaging job needs, in `destination`: the app (macOS, as a tar that keeps its links), mini_installer.exe
    (Windows) or the Linux files and icon (as a tar), plus args.gn and build.json: `info` with the digests of the other
    two, which the packaging job checks before it signs (assemble.py check-build)."""
    out, destination = Path(out), Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    if name == 'macos':
        app = out / APP
        if not app.is_dir():
            raise BuildError(f'{app} was not built.')
        if version:
            set_app_version(app, version, update_build)
        payload = destination / 'crescent-macos-arm64-app.tar'
        with tarfile.open(payload, 'w', format=tarfile.PAX_FORMAT) as tar:
            tar.add(app, arcname=APP)
    elif name == 'windows':
        installer = out / 'mini_installer.exe'
        if not installer.is_file():
            raise BuildError(f'{installer} was not built.')
        payload = destination / 'mini_installer.exe'
        shutil.copy2(installer, payload)
    else:
        payload = destination / 'crescent-linux-x64-files.tar'
        with tarfile.open(payload, 'w', format=tarfile.PAX_FORMAT) as tar:
            for item in linux_files(out):
                tar.add(out / item, arcname='files/' + item)
            if version:
                check_app_version(version)
                entry = tarfile.TarInfo('files/' + LINUX_VERSION_FILE)
                entry.size, entry.mode = len(version.encode()), 0o644
                tar.addfile(entry, io.BytesIO(version.encode()))
            icon = Path(source) / LINUX_ICON if source else None
            if icon and icon.is_file():
                tar.add(icon, arcname='crescent-browser.png')
    shutil.copy2(out / 'args.gn', destination / 'args.gn')
    record = dict(info or {}, payload=file_record(payload), argsSha256=file_record(destination / 'args.gn')['sha256'])
    (destination / 'build.json').write_bytes((json.dumps(record, indent=2, sort_keys=True) + '\n').encode())
    return sorted(p.name for p in destination.iterdir())


def command_product(args):
    require_runner(args.platform)
    pin = load_pin()
    info = {'platform': args.platform, 'cpu': PLATFORMS[args.platform]['cpu'], 'release': args.release,
            'sourceCommit': output(['git', 'rev-parse', 'HEAD'], cwd=ROOT), 'chromiumVersion': pin['version'],
            'chromiumRevision': pin['revision'], 'version': args.version or None}
    if args.version and not args.release:
        raise BuildError('--version is for a release build (--release).')
    if args.update_build and not args.version:
        raise BuildError('--update-build goes with --version.')
    names = collect_product(args.platform, SOURCE / OUT_NAME, args.out_dir, SOURCE, args.version, info, args.update_build)
    log('Product: ' + ', '.join(names))


def identities(listing):
    """The names `security find-identity -v -p codesigning` lists."""
    return re.findall(r'^\s*\d+\)\s+[0-9A-F]{40}\s+"(.+)"\s*$', listing, re.M)


def check_identities(listing, identity):
    """The keychain must hold exactly Crescent's one identity, and that must be the identity asked for."""
    names = identities(listing)
    if identity != IDENTITY or names != [IDENTITY]:
        raise BuildError(f'The signing keychain must hold exactly one identity, {IDENTITY}; it holds {len(names)}: '
                         + (', '.join(names) or 'none') + ('' if identity == IDENTITY else f' (and {identity!r} was asked for)'))
    return names[0]


def command_check_identity(args):
    listing = output(['security', 'find-identity', '-v', '-p', 'codesigning', args.keychain])
    log('Signing identity: ' + check_identities(listing, args.identity))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)

    def command(name, *, platform=True, release=False):
        sub = commands.add_parser(name)
        if platform:
            sub.add_argument('--platform', required=True, choices=sorted(PLATFORMS))
        if release:
            sub.add_argument('--release', action='store_true', help='the production identity (macOS and Windows)')
        return sub

    command('args', release=True)
    sub = command('free-disk')
    sub.add_argument('--need-gib', type=float, default=60)
    sub.add_argument('--xcode', default='', help="macOS: the earlier stages' Xcode (this command's `xcode` output)")
    command('checkout')
    for name in ('unpack-state', 'pack-state'):
        sub = command(name, release=True)
        sub.add_argument('--stage', type=int, required=True)
        sub.add_argument('--file', required=True)
    sub = command('prepare', release=True)
    sub.add_argument('--version', default='', help='the release version (Windows: written beside the program, into the installer)')
    sub.add_argument('--update-build', type=int, help='the release\'s update-manifest build number (Windows: written beside the version)')
    sub = command('build')
    sub.add_argument('--stop-at', type=float, required=True, help='seconds since the epoch')
    sub.add_argument('--last', action='store_true', help='fail when the build is not done (the last stage)')
    sub = command('product', release=True)
    sub.add_argument('--out-dir', required=True)
    sub.add_argument('--version')
    sub.add_argument('--update-build', type=int, help='the release\'s update-manifest build number (macOS: written as CrescentUpdateBuild)')
    sub = command('check-identity', platform=False)
    sub.add_argument('--keychain', required=True)
    sub.add_argument('--identity', required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == 'args':
            sys.stdout.write(release_args(args.platform, args.release))
        else:
            {'free-disk': command_free_disk, 'checkout': command_checkout, 'unpack-state': command_unpack_state,
             'prepare': command_prepare, 'build': command_build, 'pack-state': command_pack_state,
             'product': command_product, 'check-identity': command_check_identity}[args.command](args)
    except (BuildError, ValueError) as error:
        print(f'::error::{error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
