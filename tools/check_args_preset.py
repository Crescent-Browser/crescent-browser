#!/usr/bin/env python3
"""Check that the production GN preset differs from the development one only on purpose.

tools/chromium-args.production.gn must set exactly the keys of
tools/chromium-args.gn to the same values, except the performance/packaging
keys in INTENDED, which it must set to exactly the values listed there. A key
that touches security (sandboxing, sanitizers, DCHECK, hardening, memory
safety, API keys and the privacy settings, ...) may never be added, removed or
changed by the preset, so a performance edit cannot weaken it. Only plain
`name = value` lines are accepted (no `if`, `import`, `+=`), so what the file
says is what GN gets.

With --chromium SRC it also says whether the PGO profile the pinned checkout
names for Mac arm64 has been fetched (it is needed for chrome_pgo_phase = 2);
--require-pgo-profile makes a missing one an error. Nothing is built or fetched.

It also holds tools/chromium-args.windows.gn, the development settings for Windows,
to tools/chromium-args.gn: the same, without the macOS keys and with the CPU.
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEVELOPMENT = ROOT / 'tools/chromium-args.gn'
PRODUCTION = ROOT / 'tools/chromium-args.production.gn'
WINDOWS = ROOT / 'tools/chromium-args.windows.gn'
# The only ways the Windows development file differs from the macOS one.
MAC_ONLY = ('use_system_xcode', 'mac_min_system_version')
WINDOWS_ONLY = {'target_cpu': '"x64"'}
# key: (development value or None when unset, production value)
INTENDED = {
    'is_component_build': ('true', 'false'),
    'is_official_build': ('false', 'true'),
    'chrome_pgo_phase': (None, '2'),
    'use_thin_lto': (None, 'true'),
}
# Production must also say these, equal to the development file.
REQUIRED_SAME = {'is_debug': 'false', 'symbol_level': '0', 'is_chrome_branded': 'false'}
# DCHECK settings only a DCHECK build can have: the development file must set exactly these, and the production
# file must leave them unset (an official build compiles DCHECKs out; GN refuses either key without them). They
# change how a failed DCHECK is handled in development builds, never what a release checks.
DEVELOPMENT_ONLY = {'dcheck_is_configurable': 'true', 'enable_expensive_dchecks': 'false'}
SECURITY = re.compile(
    r'sandbox|asan|msan|tsan|ubsan|lsan|hwasan|sanitiz|cfi|dcheck|check_|_checks|assert|harden|fortify|'
    r'stack_protector|init_stack|partition_alloc|backup_ref_ptr|raw_ptr|miracle|dangling|libcxx|safe_|'
    r'pointer_compression|v8_enable_|nacl|seccomp|pac_|bti|mte|control_flow|exclude_unwind|'
    r'google_|api_key|client_id|client_secret|fieldtrial|hangout|is_debug|enable_debug|crash|minidump|'
    r'widevine|cdm|proprietary_codecs|ffmpeg_branding|branding|mac_min_system_version|mac_deployment')


def parse(text, name='args'):
    """{key: normalized value} from plain GN assignments. Raises ValueError."""
    values = {}
    pending = None
    for number, raw in enumerate(text.splitlines(), 1):
        line = _strip_comment(raw).strip()
        if pending is not None:
            pending[1] += ' ' + line
            if _balanced(pending[1]):
                values[pending[0]] = _normalize(pending[1])
                pending = None
            continue
        if not line:
            continue
        match = re.fullmatch(r'([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+)', line)
        if not match or match.group(2).startswith('='):
            raise ValueError(f'{name}:{number}: only `name = value` lines are allowed: {raw.strip()}')
        key, value = match.groups()
        if key in values:
            raise ValueError(f'{name}:{number}: {key} is set twice')
        if _balanced(value):
            values[key] = _normalize(value)
        else:
            pending = [key, value]
    if pending is not None:
        raise ValueError(f'{name}: unterminated value for {pending[0]}')
    return values


def _strip_comment(line):
    out, quoted = [], False
    for ch in line:
        if ch == '"':
            quoted = not quoted
        if ch == '#' and not quoted:
            break
        out.append(ch)
    return ''.join(out)


def _balanced(value):
    unquoted = re.sub(r'"[^"]*"', '""', value)
    return unquoted.count('[') == unquoted.count(']') and unquoted.count('"') % 2 == 0


def _normalize(value):
    parts = re.split(r'("[^"]*")', value)
    return ''.join(part if part.startswith('"') else re.sub(r'\s+', '', part) for part in parts)


# Keys the production file may leave out (or empty) although the development file sets them: why.
OPTIONAL_DROPS = {'root_extra_deps': 'the import smoke-test targets; a release build does not need them'}

# The PGO profile each macOS architecture builds with is named in these files of the checkout (chrome/build/).
PGO_FILES = {'arm64': ['mac-arm'], 'x64': ['mac'], 'universal': ['mac-arm', 'mac']}


def check(development, production):
    """Problems (strings); empty when the preset is acceptable."""
    problems = []
    for key, (dev_value, prod_value) in INTENDED.items():
        if SECURITY.search(key):
            problems.append(f'internal: intended key {key} looks security-relevant')
        if development.get(key) != dev_value:
            problems.append(f'development file: {key} is {development.get(key)}, the checker expects {dev_value}')
        if production.get(key) != prod_value:
            problems.append(f'production file: {key} must be {prod_value}, is {production.get(key)}')
    for key, value in REQUIRED_SAME.items():
        if production.get(key) != value or development.get(key) != value:
            problems.append(f'{key} must be {value} in both files')
    for key, value in DEVELOPMENT_ONLY.items():
        if development.get(key) != value:
            problems.append(f'development file: {key} is {development.get(key)}, the checker expects {value}')
        if key in production:
            problems.append(f'production file: {key} must be unset (an official build has no DCHECKs), is {production[key]}')
    for key in sorted(set(development) | set(production)):
        if key in INTENDED or key in DEVELOPMENT_ONLY:
            continue
        if key in OPTIONAL_DROPS and production.get(key) in (None, '[]'):
            continue  # test targets the development file builds; a release build need not
        if development.get(key) != production.get(key):
            what = ('weakens or changes a security-relevant setting' if SECURITY.search(key)
                    else 'is not an intended performance/packaging difference')
            problems.append(f'{key}: development {development.get(key)}, production {production.get(key)} — {what}')
    return problems


def check_windows(development, windows):
    """Problems (strings); empty when the Windows file differs from the development one only as it must."""
    problems = [f'Windows file: {key} is a macOS key' for key in MAC_ONLY if key in windows]
    problems += [f'Windows file: {key} must be {value}, is {windows.get(key)}'
                 for key, value in WINDOWS_ONLY.items() if windows.get(key) != value]
    for key in sorted(set(development) | set(windows)):
        if key not in MAC_ONLY and key not in WINDOWS_ONLY and development.get(key) != windows.get(key):
            problems.append(f'Windows file: {key} is {windows.get(key)}, the development file has {development.get(key)}')
    return problems


def pgo_profile(source, target='mac-arm'):
    """(profile name, fetched?) for the pinned checkout, or (None, False)."""
    txt = Path(source) / f'chrome/build/{target}.pgo.txt'
    if not txt.is_file():
        return None, False
    name = txt.read_text(encoding='utf-8').strip()
    return name, (Path(source) / 'chrome/build/pgo_profiles' / name).is_file()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--development', type=Path, default=DEVELOPMENT)
    parser.add_argument('--production', type=Path, default=PRODUCTION)
    parser.add_argument('--windows', type=Path, default=WINDOWS)
    parser.add_argument('--chromium', type=Path, help='a Chromium src checkout to look for the PGO profile in')
    parser.add_argument('--require-pgo-profile', action='store_true')
    parser.add_argument('--arch', choices=sorted(PGO_FILES), default='arm64',
                        help='the macOS target, which decides the PGO profile looked for (default arm64)')
    args = parser.parse_args(argv)
    try:
        development = parse(args.development.read_text(encoding='utf-8'), args.development.name)
        production = parse(args.production.read_text(encoding='utf-8'), args.production.name)
        windows = parse(args.windows.read_text(encoding='utf-8'), args.windows.name)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    problems = check(development, production) + check_windows(development, windows)
    if args.chromium:
        for target in PGO_FILES[args.arch]:
            name, fetched = pgo_profile(args.chromium, target)
            if name is None:
                problems.append(f'{args.chromium} names no {args.arch} PGO profile (chrome/build/{target}.pgo.txt)')
            elif fetched:
                print(f'PGO profile present: chrome/build/pgo_profiles/{name}')
            else:
                message = (f'PGO profile {name} ({target}) is not fetched; set custom_vars checkout_pgo_profiles = True '
                           'in .gclient and run gclient runhooks before an official build')
                if args.require_pgo_profile:
                    problems.append(message)
                else:
                    print('note: ' + message)
    for problem in problems:
        print('error: ' + problem, file=sys.stderr)
    if problems:
        return 1
    changed = ', '.join(f'{k} = {production[k]}' for k in INTENDED)
    dev_only = ', '.join(f'{k} = {v}' for k, v in DEVELOPMENT_ONLY.items())
    print(f'{args.production.name} differs from {args.development.name} only in: {changed}; '
          f'and leaves out the development-only DCHECK settings: {dev_only}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
