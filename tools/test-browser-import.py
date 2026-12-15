#!/usr/bin/env python3
"""Exercise the compiled native importer using only disposable source fixtures."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / '.cache/chromium/src/out/Crescent/browser_import_smoke'


def moz_literal(value):
    text = json.dumps(value).encode()
    n = len(text)
    encoded = bytearray([min(n, 15) << 4])
    if n >= 15:
        remainder = n - 15
        while remainder >= 255:
            encoded.append(255)
            remainder -= 255
        encoded.append(remainder)
    return b'mozLz40\0' + struct.pack('<I', n) + encoded + text


def hashes(folder):
    return {str(f.relative_to(folder)): hashlib.sha256(f.read_bytes()).hexdigest()
            for f in folder.rglob('*') if f.is_file()}


def run(arguments, expected=0, timeout=30):
    result = subprocess.run([str(BINARY), *map(str, arguments)],
                            capture_output=True, text=True, timeout=timeout)
    assert result.returncode == expected, (arguments, result.returncode,
                                            result.stdout, result.stderr)
    return result


def main():
    results = []
    with tempfile.TemporaryDirectory(prefix='crescent-import-check-') as scratch:
        scratch = Path(scratch).resolve()
        for browser in ['Arc', 'Chrome', 'Dia', 'Zen']:
            fixture = ROOT / f'fixtures/import/{browser.lower()}-snapshot.json'
            run([fixture])
            results.append({'browser': browser, 'case': 'graph, identity, mutation, quarantine and compressed-input invariants', 'pass': True})
            snapshot = json.loads(fixture.read_text())
            source = scratch / browser
            source.mkdir()
            (source / 'Local State').write_text(json.dumps({'profile': {'info_cache': {
                p['key']: {'name': p['name']} for p in snapshot['profiles']}}}))
            if browser == 'Arc':
                (source / 'StorableSidebar.json').write_text(json.dumps(snapshot['arc']))
            for profile in snapshot['profiles']:
                folder = source / profile['key']
                folder.mkdir()
                if browser == 'Zen':
                    (folder / 'prefs.js').write_text('// Synthetic fixture, never executed.\n')
                    if 'session' in profile:
                        (folder / 'zen-sessions.jsonlz4').write_bytes(moz_literal(profile['session']))
                else:
                    (folder / 'Preferences').write_text('{}')
                if 'bookmarks' in profile:
                    (folder / 'Bookmarks').write_text(json.dumps(profile['bookmarks']))
                # These files are deliberately outside the intake allowlist.
                (folder / 'Login Data').write_text('TEST-SENTINEL-NOT-A-DATABASE')
                (folder / 'Cookies').write_text('TEST-SENTINEL-NOT-A-DATABASE')
                (folder / 'LOCK').write_bytes(b'')
            args = [f'--snapshot-directory={source}', f'--source={browser}']
            before = hashes(source)
            run(args)
            assert hashes(source) == before, 'Source modified during import intake'
            results.append({'browser': browser, 'case': 'read-only real folder layout and source hash equality', 'pass': True})
            if browser == 'Dia':
                # Dia 1.56.2 also writes an opaque native tabs.db. Its mere
                # presence must prevent an all-tabs-covered result, without
                # opening the store or accessing any source encryption key.
                native_store = source / snapshot['profiles'][0]['key'] / 'tabs.db'
                native_store.write_bytes(b'SYNTHETIC-OPAQUE-STORE')
                before = hashes(source)
                run([*args, '--expect-issue=dia-native-tab-store-unverified-total-unknown'])
                assert hashes(source) == before
                results.append({'browser': browser, 'case': 'opaque native organization explicitly reports unknown coverage without being read', 'pass': True})
            lock = source / 'SingletonLock'
            lock.write_text('synthetic active browser')
            before = hashes(source)
            run(args)  # A running source is read, never modified.
            assert hashes(source) == before, 'Source modified while running'
            lock.unlink()
            link = scratch / f'{browser}-linked'
            link.symlink_to(source, target_is_directory=True)
            run([f'--snapshot-directory={link}', f'--source={browser}'], 3)
            results.append({'browser': browser, 'case': 'running source read unchanged; linked root rejected', 'pass': True})
            profile_dir = source / snapshot['profiles'][0]['key']
            parked = scratch / f'{browser}-parked-profile'
            profile_dir.rename(parked)
            profile_dir.symlink_to(parked, target_is_directory=True)
            run(args, 3)
            profile_dir.unlink()
            parked.rename(profile_dir)
            results.append({'browser': browser, 'case': 'linked Profile rejected without silently importing an empty replacement', 'pass': True})
            if browser == 'Arc':
                (source / 'User Data').symlink_to(source, target_is_directory=True)
                run(args, 3)
                (source / 'User Data').unlink()
                results.append({'browser': browser, 'case': 'linked Arc User Data root rejected', 'pass': True})
            if browser == 'Zen':
                folder = source / snapshot['profiles'][0]['key']
                lock = folder / '.parentlock'
                with lock.open('w') as handle:
                    fcntl.lockf(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    before = hashes(source)
                    run(args)  # Running Zen: read without touching its lock.
                    assert hashes(source) == before
                # Mozilla leaves the file behind; the importer must query the
                # kernel lock without creating/truncating/locking source data.
                before = hashes(source)
                run(args)
                assert hashes(source) == before
                results.append({'browser': browser, 'case': 'running (held fcntl lock) and stopped Gecko sources read unchanged', 'pass': True})
                session = folder / 'zen-sessions.jsonlz4'
                saved_session = session.read_bytes()
                session.unlink()
                session.symlink_to(scratch / 'missing-gecko-session')
                run(args, 3)
                session.unlink()
                session.write_bytes(saved_session)
                results.append({'browser': browser, 'case': 'dangling compressed session rejected', 'pass': True})
            else:
                preferences = source / snapshot['profiles'][0]['key'] / 'Preferences'
                original = preferences.read_bytes()
                outside = scratch / f'{browser}-outside.json'
                outside.write_text('{}')
                preferences.unlink()
                preferences.symlink_to(outside)
                run(args, 3)
                preferences.unlink()
                preferences.write_bytes(original)
                results.append({'browser': browser, 'case': 'linked source leaf rejected', 'pass': True})
                bookmarks = profile_dir / 'Bookmarks'
                saved_bookmarks = bookmarks.read_bytes() if bookmarks.exists() else None
                bookmarks.unlink(missing_ok=True)
                bookmarks.symlink_to(scratch / 'missing-bookmarks')
                run(args, 3)
                bookmarks.unlink()
                os.mkfifo(bookmarks)
                run(args, 3, timeout=3)
                bookmarks.unlink()
                if saved_bookmarks is not None:
                    bookmarks.write_bytes(saved_bookmarks)
                sessions = profile_dir / 'Sessions'
                for destination in [source, scratch / 'missing-sessions']:
                    sessions.symlink_to(destination, target_is_directory=True)
                    run(args, 3)
                    sessions.unlink()
                results.append({'browser': browser, 'case': 'dangling input, linked Sessions and blocking FIFO rejected', 'pass': True})
        # One source table (import_sources.h): its invariants, then every
        # Chromium-family source on Chrome's fixture in that browser's usual
        # folder layout. Synthetic data only; real browsers are never read.
        run(['--sources'])
        results.append({'browser': 'all', 'case': 'source table invariants', 'pass': True})
        # Crescent's own export file back in (synthetic file, temporary folder).
        run(['--crescent-export'])
        results.append({'browser': 'Crescent', 'case': 'export file round trip', 'pass': True})
        # The import review's rules (what comes, what stays out, and what was left out last time).
        run(['--review'])
        results.append({'browser': 'all', 'case': 'import review rules', 'pass': True})
        # Arc Spaces keep their looks: colours, light or dark, grain (synthetic Spaces).
        run(['--arc-looks'])
        results.append({'browser': 'Arc', 'case': 'Space looks', 'pass': True})
        # Importing into Default during first setup (docs/plans/onboarding-first-pull.md part B): which source takes Default, failure, retry and Undo, the Welcome folder's Space.
        run(['--import-default'])
        results.append({'browser': 'all', 'case': 'import into Default: planning, failure, retry, Undo, Welcome folder', 'pass': True})
        chrome = json.loads((ROOT / 'fixtures/import/chrome-snapshot.json').read_text())

        def chromium_layout(folder, root_profile=False):
            folder.mkdir(parents=True)
            profiles = chrome['profiles'][:1] if root_profile else chrome['profiles']
            (folder / 'Local State').write_text(json.dumps({'profile': {'info_cache': {
                ('Default' if root_profile else p['key']): {'name': p['name']} for p in profiles}}}))
            for profile in profiles:
                target = folder if root_profile else folder / profile['key']
                target.mkdir(exist_ok=True)
                (target / 'Preferences').write_text('{}')
                if 'bookmarks' in profile:
                    (target / 'Bookmarks').write_text(json.dumps(profile['bookmarks']))
                (target / 'Login Data').write_text('TEST-SENTINEL-NOT-A-DATABASE')
            return folder

        for name, folder in [('Chrome Beta', 'Google/Chrome Beta'), ('Chrome Canary', 'Google/Chrome Canary'),
                             ('Brave', 'BraveSoftware/Brave-Browser'), ('Microsoft Edge', 'Microsoft Edge'),
                             ('Vivaldi', 'Vivaldi'), ('Opera', 'com.operasoftware.Opera'), ('Comet', 'Comet'),
                             ('Chromium', 'Chromium')]:
            source = chromium_layout(scratch / 'Application Support' / folder)
            before = hashes(source)
            run([f'--snapshot-directory={source}', f'--source={name}'])
            assert hashes(source) == before, f'{name} source modified'
            results.append({'browser': name, 'case': 'usual folder layout read unchanged and normalized', 'pass': True})

        # Opera before version 104 kept its only Profile in the data folder.
        opera = chromium_layout(scratch / 'opera-legacy', root_profile=True)
        # Only Opera reads a Profile in the data folder: Brave finds no pages there.
        run([f'--snapshot-directory={opera}', '--source=Brave', '--profile-count=1'], 1)
        run([f'--snapshot-directory={opera}', '--source=Opera', '--profile-count=1'])
        # A current "Default" folder wins over the old layout: with the pages
        # moved there, the import still finds them.
        (opera / 'Default').mkdir()
        (opera / 'Default' / 'Preferences').write_text('{}')
        (opera / 'Bookmarks').rename(opera / 'Default' / 'Bookmarks')
        run([f'--snapshot-directory={opera}', '--source=Opera', '--profile-count=1'])
        results.append({'browser': 'Opera', 'case': 'older single-Profile layout read; Default folder preferred', 'pass': True})

        empty = scratch / 'not-a-browser'
        empty.mkdir()
        wrong = run([f'--snapshot-directory={empty}', '--source=Brave'], 3)
        assert 'No Brave Profiles in that folder' in wrong.stderr and 'BraveSoftware/Brave-Browser' in wrong.stderr, wrong.stderr
        unknown = run([f'--snapshot-directory={empty}', '--source=Safari'], 3)
        assert "can't import from that browser" in unknown.stderr, unknown.stderr
        results.append({'browser': 'all', 'case': 'wrong folder names the expected one; unknown source refused', 'pass': True})

        # The edge-case scenario's bookmarks (tools/import-edge-cases): every
        # name, link and folder must come across as written, in order.
        edge = scratch / 'edge' / 'Google' / 'Chrome'
        harness = ROOT / 'tools/import-edge-cases'
        subprocess.run(['node', str(harness / 'synthetic.mjs'), str(edge)], check=True, timeout=60)
        compared = subprocess.run(['node', str(harness / 'compare.mjs'), str(BINARY), 'Chrome', str(edge), '--bookmarks-only'],
                                  capture_output=True, text=True, timeout=120, check=True)
        report = json.loads(compared.stdout)
        for profile in report['profiles']:
            marks = profile['bookmarks']
            assert not marks['missing'] and not marks['extra'] and marks['order'], (profile['profile'], marks)
            assert profile['name'] == profile['expectedName'], profile
        reasons = set(report['profiles'][0]['issues'])
        assert {'title-shortened', 'oversized-field-not-imported', 'unsupported-url-retained-inert'} <= reasons, reasons
        results.append({'browser': 'Chrome', 'case': 'edge-case bookmarks and Profile names come across as written', 'pass': True})

    receipt = {'scope': 'Automated synthetic reader/converter checks only; no native UI or Store installation result',
               'cases': results, 'pass': True}
    destination = ROOT / 'build/import-automated-results.json'
    destination.parent.mkdir(exist_ok=True)
    destination.write_text(json.dumps(receipt, indent=2) + '\n')
    print(f'{len(results)} native import checks passed; {destination}')


if __name__ == '__main__':
    main()
