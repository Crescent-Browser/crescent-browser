#!/usr/bin/env python3
"""Carry Crescent's Chromium patch stack to a newer Chromium, file by file, before the checkout moves.

  rebase_chromium_patches.py merge --to 160.0.8171.0 --work DIR     3-way merge every patched file, write DIR/report.json
  rebase_chromium_patches.py verify --work DIR                      list what of our change a resolved file no longer holds
  rebase_chromium_patches.py install --work DIR [--allow-manual]    write the merged files into a checkout synced to the target

`merge` reads three versions of each file the patches touch: the pinned revision's original (base), that file with the whole
patch stack on it (ours, computed in a scratch folder: the checkout can be in any state), and the same path at the new
tag (theirs). `git merge-file` carries our changes onto theirs. Nothing in the checkout's work tree, index or HEAD is
touched: with the default provider the new tag is fetched (depth 1) into the checkout's object store, under
refs/crescent/rebase/, so its files can be read; `--provider gitiles` reads them over HTTPS instead (rate limited: it
backs off on 429).

DIR/merged/<path> holds each result, with `<<<<<<< crescent-patched` conflict markers where both sides changed the same
lines. DIR/report.json says, per file, which patch owns it and what happened: clean, conflicted (with line ranges),
deleted upstream (the edit has to be ported to wherever the code went), both added, binary changed on both sides. A string
file made by rule (tools/generate_product_strings.py) is made again from the new upstream (regenerated); where a later patch
also edits it, that patch's edits are merged onto the rule's new result (regenerated-merged, or conflict).
It also lists the upstream headers Crescent's own code includes that changed (what may stop compiling) and the version
constants of the profile databases (cookies, history, logins, web data) that changed, because a profile written by the old
build has to open in the new one.

`verify` is the check on a resolution: for each merged file it compares the lines our stack added to the base (ours against
base) with the lines the resolved file adds to the new upstream (resolved against theirs), and lists every line of ours that
no longer appears. A line may be missing for a good reason (upstream took the same change, or moved the code), but a missing
line is where a feature was lost without a compile error, so each one is read. It also lists lines our stack deleted that the
result has back (a deletion is counted by what the whole file loses, so a line only moved is not one), and fails on any
conflict marker left. A file it cannot check (a port by hand because upstream deleted the file, a binary, or a work folder
made before ours/ was kept) is listed as NOT CHECKED; files where no merge happened (new, or upstream did not touch them) are
not. `--strict` also fails on anything not covered by DIR/acknowledged.json: a path maps to a note (the whole file was read),
or to {"note": ..., "lost": [lines], "resurrected": [lines]}, which covers exactly those lines, so a later edit that drops one
more is still caught. It fails too when nothing was checked.

`install` is the next step, after the pin is bumped and the checkout synced to the target: it refuses unless the checkout's
HEAD is the report's target commit and its tracked files are unmodified (after a failed install: modified only in files its
journal names), no conflict marker is left, and nothing needs a manual port (unless `--allow-manual`). A file both sides added
is never written. Every target is checked before anything is written. Then it writes the merged files. tools/export-chromium-patches.py turns the
result back into the area patches.
"""
import argparse
import base64
import collections
import difflib
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_product_strings  # noqa: E402
import patch_stream  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CHROMIUM_URL = 'https://chromium.googlesource.com/chromium/src.git'
GITILES_HOST = 'chromium.googlesource.com'
OURS_LABEL = 'crescent-patched'
MARKER = '<<<<<<< ' + OURS_LABEL
REF_PATTERN = re.compile(r'[0-9A-Za-z][0-9A-Za-z._/-]*')

# Statuses that need no work, and those that do.
OK = ('unchanged', 'upstream-deleted', 'added', 'added-same', 'deleted', 'deleted-both', 'upstream-unchanged', 'converged', 'clean',
      'regenerated', 'regenerated-merged')
MANUAL = ('deleted-upstream', 'conflict-binary', 'conflict-deleted', 'conflict-added', 'generator-mismatch')
CONFLICT = ('conflict',) + MANUAL

# Files made by rule from the new upstream instead of merged (tools/generate_product_strings.py): {path: text -> text}.
GENERATORS = {path: generate_product_strings.transform for path in generate_product_strings.FILES}

# Profile database versions: a profile written by one build has to open in the next. (name, path, constants)
SCHEMA_WATCH = [
    ('history', 'components/history/core/browser/history_database.cc', ('kCurrentVersionNumber', 'kCompatibleVersionNumber')),
    ('cookies', 'net/extras/sqlite/sqlite_persistent_cookie_store.cc', ('kCurrentVersionNumber', 'kCompatibleVersionNumber')),
    ('logins', 'components/password_manager/core/browser/password_store/login_database.cc',
     ('kCurrentVersionNumber', 'kCompatibleVersionNumber')),
    ('web data', 'components/webdata/common/web_database.h', ('kCurrentVersionNumber',)),
    ('web data (compatible)', 'components/webdata/common/web_database.cc', ('kCompatibleVersionNumber',)),
]
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+\.h)"', re.M)
UPSTREAM_ROOTS = ('chrome/', 'components/', 'content/', 'ui/', 'base/', 'net/', 'services/', 'extensions/', 'third_party/',
                  'mojo/', 'media/', 'skia/', 'url/', 'cc/', 'gpu/', 'device/', 'storage/')


class RebaseError(Exception):
    pass


def git(repo, *args, check=True):
    result = subprocess.run(['git', '-C', str(repo), *args], capture_output=True)
    if check and result.returncode:
        raise RebaseError(f'git {" ".join(args)} failed: {result.stderr.decode(errors="replace").strip()}')
    return result


def has_commit(repo, rev):
    return git(repo, 'cat-file', '-e', rev + '^{commit}', check=False).returncode == 0


def read_blob(repo, rev, path):
    """The file's bytes at `rev`, or None when it does not exist there. `rev` itself must exist."""
    result = git(repo, 'cat-file', 'blob', f'{rev}:{path}', check=False)
    return result.stdout if result.returncode == 0 else None


class GitProvider:
    """Files at one commit of a local object database."""

    def __init__(self, repo, rev):
        if not has_commit(repo, rev):
            raise RebaseError(f'{rev} is not in {repo}: fetch it first (merge does this unless --no-fetch).')
        self.repo, self.rev = repo, rev

    def read(self, path):
        return read_blob(self.repo, self.rev, path)


class GitilesProvider:
    """Files at a ref of chromium/src over HTTPS (gitiles). Backs off on 429 and 5xx; remembers what it has read."""

    def __init__(self, ref, opener=urllib.request.urlopen, sleep=time.sleep, retries=6, cache_dir=None):
        if not REF_PATTERN.fullmatch(ref):
            raise RebaseError(f'Unusual ref name: {ref!r}')
        self.ref, self.opener, self.sleep, self.retries = ref, opener, sleep, retries
        # One folder per ref: a work folder reused for another tag must never read this tag's files.
        self.cache = Path(cache_dir) / hashlib.sha256(ref.encode()).hexdigest()[:16] if cache_dir else None
        self.requests = 0

    def url(self, path):
        return (f'https://{GITILES_HOST}/chromium/src/+/{urllib.parse.quote(self.ref)}/'
                f'{urllib.parse.quote(path)}?format=TEXT')

    def read(self, path):
        cached = self.cache / 'files' / path if self.cache else None
        missing = self.cache / 'missing' / path if self.cache else None  # separate folders: no path can collide with a marker
        if cached and cached.is_file():
            return cached.read_bytes()
        if missing and missing.is_file():
            return None
        data = self._get(path)
        if cached:
            if data is None:
                missing.parent.mkdir(parents=True, exist_ok=True)
                missing.write_bytes(b'')
            else:
                cached.parent.mkdir(parents=True, exist_ok=True)
                cached.write_bytes(data)
        return data

    def _get(self, path):
        for attempt in range(self.retries + 1):
            self.requests += 1
            try:
                with self.opener(self.url(path), timeout=60) as response:
                    return base64.b64decode(response.read())
            except urllib.error.HTTPError as error:
                code = error.code
                error.close()  # the error holds the response
                if code == 404:
                    return None
                if code not in (429, 500, 502, 503, 504) or attempt == self.retries:
                    raise RebaseError(f'gitiles answered {code} for {path} ({self.ref})')
            except urllib.error.URLError as error:
                if attempt == self.retries:
                    raise RebaseError(f'gitiles unreachable for {path}: {error.reason}')
            self.sleep(min(2 ** attempt, 60))
        raise RebaseError(f'gitiles gave no answer for {path}')


def fetch_tag(repo, tag, url=CHROMIUM_URL):
    """Fetch `tag` (depth 1, so a shallow checkout stays shallow) into the object store and keep it under
    refs/crescent/rebase/. Returns the commit. The work tree, index and HEAD are not touched."""
    if not REF_PATTERN.fullmatch(tag):
        raise RebaseError(f'Unusual tag name: {tag!r}')
    git(repo, 'fetch', '--depth', '1', '--no-tags', url, f'refs/tags/{tag}')
    commit = git(repo, 'rev-parse', 'FETCH_HEAD^{commit}').stdout.decode().strip()
    git(repo, 'update-ref', f'refs/crescent/rebase/{tag}', commit)
    return commit


def resolve_tag(tag, url=CHROMIUM_URL):
    """The commit a tag points to, from the server (one small request)."""
    if not REF_PATTERN.fullmatch(tag):
        raise RebaseError(f'Unusual tag name: {tag!r}')
    result = subprocess.run(['git', 'ls-remote', url, f'refs/tags/{tag}', f'refs/tags/{tag}^{{}}'], capture_output=True)
    lines = [line.split() for line in result.stdout.decode().splitlines() if line.strip()]
    if result.returncode or not lines:
        raise RebaseError(f'Could not resolve tag {tag} on {url}: {result.stderr.decode(errors="replace").strip()}')
    peeled = [sha for sha, ref in lines if ref.endswith('^{}')]
    return (peeled or [lines[0][0]])[0]


def is_binary(data):
    return b'\0' in data[:8192]


def merge_text(ours, base, theirs, tag):
    """(merged bytes, number of conflicts) by `git merge-file`: our changes (base to ours) carried onto theirs."""
    with tempfile.TemporaryDirectory(prefix='crescent-merge-') as scratch:
        files = []
        for name, data in (('ours', ours), ('base', base), ('theirs', theirs)):
            path = Path(scratch) / name
            path.write_bytes(data)
            files.append(str(path))
        result = subprocess.run(['git', 'merge-file', '-p', '--diff3', '-L', OURS_LABEL, '-L', 'base', '-L', f'upstream-{tag}',
                                 *files], capture_output=True)
        if result.returncode == 255:
            raise RebaseError('git merge-file failed: ' + result.stderr.decode(errors='replace').strip())
        # The exit status is the number of conflicts, but only up to 127: count the blocks themselves.
        return result.stdout, max(result.returncode, len(conflict_ranges(result.stdout, tag)))


def conflict_ranges(merged, tag):
    """[[first line, last line], ...] of each conflict block (1-based) in merged text. A block is the marker sequence
    `<<<<<<< crescent-patched`, `||||||| base`, `=======`, `>>>>>>> upstream-<tag>` in that order, so a line of file content
    that looks like one marker (inside the base section, say) does not end a block early."""
    ranges, start, state = [], None, None
    for number, line in enumerate(merged.decode(errors='replace').split('\n'), 1):
        line = line.rstrip('\r')
        if state is None and line.startswith(MARKER):
            start, state = number, 'ours'
        elif state == 'ours' and line.startswith('||||||| base'):
            state = 'base'
        elif state == 'base' and line == '=======':
            state = 'theirs'
        elif state == 'theirs' and line == f'>>>>>>> upstream-{tag}':
            ranges.append([start, number])
            start, state = None, None
    return ranges


def classify(base, patched, new, tag):
    """(status, merged bytes or None, conflicts) for one file."""
    if base is None:
        if patched is None:
            return 'unchanged', new, 0
        if new is None:
            return 'added', patched, 0
        if new == patched:
            return 'added-same', patched, 0
        return 'conflict-added', patched, 1
    if patched is None:
        if new is None:
            return 'deleted-both', None, 0
        if new == base:
            return 'deleted', None, 0
        return 'conflict-deleted', None, 1
    if patched == base:
        return ('upstream-deleted', None, 0) if new is None else ('unchanged', new, 0)
    if new is None:
        return 'deleted-upstream', None, 1
    if new == base:
        return 'upstream-unchanged', patched, 0
    if new == patched:
        return 'converged', patched, 0
    if is_binary(base) or is_binary(patched) or is_binary(new):
        return 'conflict-binary', None, 1
    merged, conflicts = merge_text(patched, base, new, tag)
    return ('clean' if conflicts == 0 else 'conflict'), merged, conflicts


def classify_generated(base, patched, new, generate, tag):
    """(status, merged bytes or None, conflicts) for a file made by rule. The rule must reproduce our current version
    from the base exactly, or it cannot be trusted to carry the change to the new upstream. A later patch may also edit
    the file, stacked on the rule's result (tools/export-chromium-patches.py): then our version must be one the rule
    leaves as it is, and that patch's edits are merged onto the rule's result for the new upstream (`regenerated-merged`,
    or `conflict`). The rule's own edits are on both sides of that merge, so they never conflict."""
    if base is None or patched is None:
        return 'generator-mismatch', None, 1
    ours, rule_base = patched.decode(), generate(base.decode())
    if ours != rule_base and generate(ours) != ours:
        return 'generator-mismatch', None, 1
    if new is None:
        return 'deleted-upstream', None, 1
    rule_new = generate(new.decode()).encode()
    if ours == rule_base:
        return 'regenerated', rule_new, 0
    merged, conflicts = merge_text(patched, rule_base.encode(), rule_new, tag)
    return ('regenerated-merged' if conflicts == 0 else 'conflict'), merged, conflicts


def owners(patches):
    """{path: [patch file names]} for every file the patches touch."""
    found = {}
    for patch in patches:
        for name in patch_stream.files_of([patch]):
            found.setdefault(name, []).append(Path(patch).name)
    return found


def overlay_includes(overlay_files, read_base):
    """Upstream headers that Crescent's staged overlay includes: sorted paths that exist at the base revision."""
    headers = set()
    for path in overlay_files:
        if Path(path).suffix not in ('.cc', '.h', '.mm', '.c'):
            continue
        text = Path(path).read_text(errors='replace')
        for header in INCLUDE.findall(text):
            if header.startswith(UPSTREAM_ROOTS) and read_base(header) is not None:
                headers.add(header)
    return sorted(headers)


def schema_values(read):
    """[{name, path, values: {constant: number or None}}] for the watched database files."""
    found = []
    for name, path, constants in SCHEMA_WATCH:
        data = read(path)
        text = data.decode(errors='replace') if data is not None else ''
        values = {}
        for constant in constants:
            match = re.search(rf'\b{constant}\s*=\s*(\d+)', text)
            values[constant] = int(match.group(1)) if match else None
        found.append({'name': name, 'path': path, 'values': values})
    return found


def run_merge(source, patches, base_rev, read_new, tag, work, overlay_paths=(), commit=None, base_version=None,
              generators=None):
    """The whole `merge` step; returns the report (also written to work/report.json)."""
    source, work = Path(source), Path(work)
    patches = [Path(p) for p in patches]

    def read_base(path):
        return read_blob(source, base_rev, path)

    generators = GENERATORS if generators is None else generators
    patched = patch_stream.patched_files(patches, read_base)
    for name in patched:
        safe_relpath(name)
    owner = owners(patches)
    entries, by_patch = [], {}
    for path in sorted(patched):
        base, new = read_base(path), read_new(path)
        if path in generators:
            status, merged, conflicts = classify_generated(base, patched[path], new, generators[path], tag)
        else:
            status, merged, conflicts = classify(base, patched[path], new, tag)
        entry = {'path': path, 'patch': owner.get(path, ['?'])[0], 'patches': owner.get(path, ['?']), 'status': status,
                 'conflicts': conflicts, 'upstreamChanged': new != base}
        if path in generators and status in ('regenerated-merged', 'conflict'):
            entry['onRule'] = True  # merged onto the rule's results: `verify` compares against those, not upstream's
        if status == 'conflict':
            entry['regions'] = conflict_ranges(merged, tag)
        entries.append(entry)
        if merged is not None:
            target = work / 'merged' / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(merged)
        if patched[path] is not None and status in ('conflict', 'clean', 'regenerated', 'regenerated-merged', 'deleted-upstream',
                                                   'conflict-binary'):
            ours = work / 'ours' / path
            ours.parent.mkdir(parents=True, exist_ok=True)
            ours.write_bytes(patched[path])
        for patch_name in entry['patches']:  # a file two patches edit counts under each of them
            slot = by_patch.setdefault(patch_name, {'files': 0, 'upstreamChanged': 0, 'conflictFiles': 0, 'conflictRegions': 0})
            slot['files'] += 1
            slot['upstreamChanged'] += entry['upstreamChanged']
            if status in CONFLICT:
                slot['conflictFiles'] += 1
                slot['conflictRegions'] += conflicts
    changed_headers = [h for h in overlay_includes(overlay_paths, read_base) if read_new(h) != read_base(h)] if overlay_paths else []
    base_schema, new_schema = schema_values(read_base), schema_values(read_new)
    schema = [{**b, 'new': n['values'], 'changed': b['values'] != n['values']} for b, n in zip(base_schema, new_schema)]
    status_counts = {}
    for entry in entries:
        status_counts[entry['status']] = status_counts.get(entry['status'], 0) + 1
    report = {
        'schemaVersion': 1,
        'from': {'version': base_version, 'revision': base_rev},
        'to': {'tag': tag, 'commit': commit},
        'summary': {
            'files': len(entries),
            'upstreamChanged': sum(e['upstreamChanged'] for e in entries),
            'conflictFiles': sum(e['status'] in CONFLICT for e in entries),
            'conflictRegions': sum(e['conflicts'] for e in entries if e['status'] in CONFLICT),
            'manual': sum(e['status'] in MANUAL for e in entries),
            'byStatus': dict(sorted(status_counts.items())),
        },
        'byPatch': dict(sorted(by_patch.items())),
        'files': entries,
        'overlayHeadersChanged': changed_headers,
        'overlayHeadersChecked': len(overlay_includes(overlay_paths, read_base)) if overlay_paths else None,  # None: not checked
        'schema': schema,
        'schemaChanged': any(item['changed'] for item in schema),
    }
    work.mkdir(parents=True, exist_ok=True)
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def describe(report):
    lines = [f"Rebase to {report['to']['tag']}: {report['summary']['files']} files, "
             f"{report['summary']['upstreamChanged']} changed upstream, {report['summary']['conflictFiles']} conflicted "
             f"({report['summary']['conflictRegions']} regions), {report['summary']['manual']} need a manual port."]
    for name, slot in report['byPatch'].items():
        lines.append(f"  {name}: {slot['files']} files, {slot['upstreamChanged']} changed upstream, "
                     f"{slot['conflictFiles']} conflicted ({slot['conflictRegions']} regions)")
    for entry in report['files']:
        if entry['status'] in CONFLICT:
            lines.append(f"  - {entry['status']}: {entry['path']} ({entry['patch']})")
    if report['overlayHeadersChecked'] is None:
        lines.append('The upstream headers that Crescent\'s own code includes were NOT checked (--no-overlay or the gitiles provider).')
    elif report['overlayHeadersChanged']:
        lines.append(f"{len(report['overlayHeadersChanged'])} of {report['overlayHeadersChecked']} upstream headers that "
                     'Crescent\'s own code includes changed.')
    for item in report['schema']:
        if item['changed']:
            lines.append(f"Schema changed: {item['name']} {item['values']} -> {item['new']}")
    return '\n'.join(lines)


def safe_relpath(name):
    """A path from a patch or a report, checked to be a plain relative path inside the tree: no absolute path, no `..`,
    no empty or `.` part, no NUL."""
    parts = name.split('/')
    if not name or name.startswith('/') or '\0' in name or '\\' in name or any(part in ('', '.', '..') for part in parts):
        raise RebaseError(f'Unsafe path: {name!r}')
    return name


# Lines with no meaning of their own. `return;`, `break;`, `else {` and `#endif` are NOT here: dropping the `return;` that stops
# a Crescent hook from falling through into upstream's code compiles fine and is exactly what verify must catch.
TRIVIAL = frozenset({'', '{', '}', '};', ');', '});'})


def added_lines(old, new):
    """Counter of the stripped, non-trivial lines that `new` adds to `old` (insertions and replacements), by line diff."""
    old_lines, new_lines = old.decode(errors='replace').split('\n'), new.decode(errors='replace').split('\n')
    found = collections.Counter()
    for tag, _, _, j1, j2 in difflib.SequenceMatcher(None, old_lines, new_lines, autojunk=False).get_opcodes():
        if tag in ('insert', 'replace'):
            for line in new_lines[j1:j2]:
                line = line.strip()
                if line not in TRIVIAL:
                    found[line] += 1
    return found


def line_counts(data):
    """Counter of the stripped, non-trivial lines of a file's bytes."""
    return collections.Counter(line for line in (l.strip() for l in data.decode(errors='replace').split('\n'))
                               if line not in TRIVIAL)


def resurrected_lines(base, patched, theirs, resolved):
    """[line, ...] the resolved file has more copies of than upstream's file plus our own net change to that line allows, for
    lines upstream still has. That is a deletion that came back (upstream kept a line we removed, a hook that suppresses a call,
    a feature switched off, and the resolution kept it too), and also a line we only wrapped (a guard around an upstream call)
    that the resolution kept in both forms. A line our stack only moved is neither: its count is the same everywhere."""
    in_base, in_patched, in_theirs, in_result = (line_counts(data) for data in (base, patched, theirs, resolved))
    back = []
    for line in sorted(set(in_base) | set(in_patched)):
        if not in_theirs[line]:
            continue
        allowed = max(0, in_theirs[line] + in_patched[line] - in_base[line])
        back.extend([line] * max(0, in_result[line] - allowed))
    return sorted(back)


def lost_lines(base, patched, theirs, resolved):
    """[line, ...] our change added (patched against base) that the resolved file does not add to `theirs`."""
    ours = added_lines(base, patched)
    kept = added_lines(theirs, resolved)
    missing = ours - kept
    return sorted(missing.elements())


# Statuses with nothing to check. A regenerated file is made from the new upstream by rule (upstream rewording is not a loss,
# and the generator's own `check` proves the rule). The others involved no merge: the result is our file as it was (a new file,
# or upstream did not touch it, or both sides made the same change), or the file is deleted, so no line of ours can be lost.
NOTHING_TO_CHECK = ('regenerated', 'deleted', 'deleted-both', 'upstream-deleted', 'added', 'added-same', 'unchanged',
                    'upstream-unchanged', 'converged')


def verify(work, source, base_rev, read_new, skipped=None, generators=None):
    """[{path, patch, status, markers, lost: [...], resurrected: [...]}] for the merged files of `work`, from report.json.
    A file the metric cannot check (ported by hand because upstream deleted it, binary, or a work folder made before `ours/`
    was kept) is not in the list; when `skipped` is a list, a (path, patch, status, reason) tuple is appended for each."""
    work = Path(work)
    report = json.loads((work / 'report.json').read_text())
    found = []
    for entry in report['files']:
        if entry['status'] in NOTHING_TO_CHECK:
            continue
        merged = work / 'merged' / entry['path']

        def skip(reason):
            if skipped is not None:
                skipped.append((entry['path'], entry['patch'], entry['status'], reason))
        if not merged.is_file():
            skip('no merged file (a port by hand, or never resolved)')
            continue
        base = read_blob(source, base_rev, entry['path'])
        theirs = read_new(entry['path'])
        resolved = merged.read_bytes()
        if base is None or theirs is None or is_binary(resolved):
            skip('binary, or missing from a revision')
            continue
        if entry.get('onRule'):  # a later patch's edits, merged onto the rule's results: the rule's own edits are no loss
            generate = (GENERATORS if generators is None else generators).get(entry['path'])
            if generate is None:
                skip('made by a rule this tool no longer has')
                continue
            base, theirs = generate(base.decode()).encode(), generate(theirs.decode()).encode()
        patched_path = work / 'ours' / entry['path']
        patched = patched_path.read_bytes() if patched_path.is_file() else None
        if patched is None:
            skip('no ours/ copy (a work folder made by an older merge)')
            continue
        found.append({'path': entry['path'], 'patch': entry['patch'], 'status': entry['status'],
                      'markers': conflict_markers_in(merged), 'lost': lost_lines(base, patched, theirs, resolved),
                      'resurrected': resurrected_lines(base, patched, theirs, resolved)})
    return found


def load_acknowledged(path):
    """{path: note string, or {"note": str, "lost": [str], "resurrected": [str]}} from `path`, or {} when there is no file.
    Raises RebaseError for anything else: a half-read acknowledgement must not turn into a traceback or a silent pass."""
    path = Path(path)
    if not path.is_file():
        return {}
    data = json.loads(path.read_text())
    if not isinstance(data, dict):
        raise RebaseError(f'{path.name} must be an object mapping paths to notes.')
    for name, entry in data.items():
        if isinstance(entry, str):
            continue
        ok = isinstance(entry, dict) and isinstance(entry.get('note', ''), str) and all(
            isinstance(entry.get(key, []), list) and all(isinstance(line, str) for line in entry.get(key, []))
            for key in ('lost', 'resurrected'))
        if not ok:
            raise RebaseError(f'{path.name}: the entry for {name!r} must be a note, or an object with a note and lists of lines '
                              f'("lost", "resurrected").')
    return data


def unacknowledged_lines(item, entry):
    """(lost, resurrected) lines of `item` that the acknowledgement `entry` does not cover. `entry` is None (nothing is
    acknowledged), a string (the whole file was looked at: legacy, covers any lines) or {"note", "lost": [...], "resurrected":
    [...]}, which covers exactly those lines, so a later edit that drops one more line is still reported."""
    if entry is None:
        return list(item['lost']), list(item['resurrected'])
    if isinstance(entry, str):
        return [], []
    return (sorted((collections.Counter(item['lost']) - collections.Counter(entry.get('lost', []))).elements()),
            sorted((collections.Counter(item['resurrected']) - collections.Counter(entry.get('resurrected', []))).elements()))


def acknowledgement_note(entry):
    return entry if isinstance(entry, str) else (entry or {}).get('note', '')


def conflict_markers_in(path):
    return any(line.startswith(MARKER) for line in Path(path).read_text(errors='replace').splitlines())


INSTALL_JOURNAL = 'install-journal.json'
# Statuses whose merged file is never written: someone has to decide first.
NO_WRITE = ('deleted-upstream', 'conflict-deleted', 'conflict-binary', 'conflict-added', 'upstream-deleted')


def refuse_symlink(source, name):
    """Raises unless `name` and every folder above it, inside `source`, are real (not symbolic links)."""
    current = Path(source)
    for part in name.split('/'):
        current = current / part
        if current.is_symlink():
            raise RebaseError(f'{name} is, or sits under, a symbolic link: refusing to touch it.')


def plan_install(report, work):
    """[('write' or 'delete', path)] the install will do, in order."""
    planned = []
    for entry in report['files']:
        if entry['status'] in ('deleted', 'deleted-both'):
            planned.append(('delete', entry['path']))
        elif entry['status'] not in NO_WRITE and (Path(work) / 'merged' / entry['path']).is_file():
            planned.append(('write', entry['path']))
    return planned


def dirty_tracked_paths(source):
    """The tracked files `git status` reports as modified, staged or renamed (both names of a rename), read with -z so
    paths with spaces or non-ASCII names come out as they are."""
    out = git(source, 'status', '--porcelain', '-z', '--untracked-files=no').stdout.decode(errors='surrogateescape')
    fields = out.split('\0')
    paths, index = [], 0
    while index < len(fields):
        entry = fields[index]
        index += 1
        if len(entry) < 4:
            continue
        paths.append(entry[3:])
        if entry[0] in 'RC' or entry[1] in 'RC':  # a rename or copy: the next field is the old name
            if index < len(fields) and fields[index]:
                paths.append(fields[index])
            index += 1
    return paths


def report_digest(work):
    return hashlib.sha256((Path(work) / 'report.json').read_bytes()).hexdigest()


def run_install(work, source, allow_manual=False):
    """Write the merged files into `source`. Returns the list of paths written or removed.

    Nothing is written until every target has been checked (safe path, not a symbolic link, not a folder, no file where a
    folder is needed). Then a journal of what is about to change is written, tied to this exact report, so after a failure
    halfway (a full disk, say) the same command can be run again: the checkout's modified files may then only be ones
    both the journal and this run's plan name. A finished install removes the journal, so a second one is refused until
    the checkout is clean again and can never overwrite hand edits."""
    work, source = Path(work), Path(source)
    report = json.loads((work / 'report.json').read_text())
    target = report['to'].get('commit')
    if not target:
        raise RebaseError('report.json has no target commit: it was made by a run that did not fetch the tag.')
    head = git(source, 'rev-parse', 'HEAD').stdout.decode().strip()
    if head != target:
        raise RebaseError(f'The checkout is at {head}, not the report\'s target {target}: sync it to the new pin first.')
    for entry in report['files']:
        safe_relpath(entry['path'])
    planned = plan_install(report, work)
    names = [name for _, name in planned]
    digest = report_digest(work)
    journal = work / INSTALL_JOURNAL
    try:
        dirty = dirty_tracked_paths(source)
        if dirty:
            known = json.loads(journal.read_text()) if journal.is_file() else {}
            allowed = set(known.get('paths', [])) & set(names) if known.get('report') == digest else set()
            if set(dirty) - allowed:
                raise RebaseError('The checkout has modified tracked files; undo the old stack first '
                                  '(apply-chromium-patches.py --reverse):\n' + '\n'.join(sorted(set(dirty) - allowed))[:600])
        manual = [e for e in report['files'] if e['status'] in MANUAL]
        if manual and not allow_manual:
            raise RebaseError('These files need a manual port (pass --allow-manual once they are planned):\n'
                              + '\n'.join(f"  {e['status']}: {e['path']}" for e in manual))
        missing = [e['path'] for e in report['files'] if e['status'] == 'conflict' and not (work / 'merged' / e['path']).is_file()]
        if missing:
            raise RebaseError('Merged files are missing from the work folder:\n' + '\n'.join('  ' + p for p in missing))
        left = [e['path'] for e in report['files'] if e['status'] == 'conflict' and conflict_markers_in(work / 'merged' / e['path'])]
        if left:
            raise RebaseError('Conflict markers remain in:\n' + '\n'.join('  ' + p for p in left))
        for action, name in planned:  # check everything before writing anything
            refuse_symlink(source, name)
            if action == 'write':
                if (source / name).is_dir():
                    raise RebaseError(f'{name} is a folder in the checkout, not a file.')
                folder = source
                for part in Path(name).parent.parts:
                    folder = folder / part
                    if folder.exists() and not folder.is_dir():
                        raise RebaseError(f'{name}: {folder} exists and is not a folder.')
        journal.write_text(json.dumps({'report': digest, 'commit': target, 'paths': names}, indent=2) + '\n')
    except OSError as error:
        raise RebaseError(f'Install could not start ({error}); nothing was written.')
    written = []
    try:
        for action, name in planned:
            path = source / name
            if action == 'delete':
                if path.exists():
                    path.unlink()
                    written.append(name)
                continue
            mode = path.stat().st_mode if path.exists() else 0o644
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(work / 'merged' / name, path)
            os.chmod(path, mode)
            written.append(name)
    except OSError as error:
        raise RebaseError(f'Install stopped at {name} ({error}) after {len(written)} of {len(planned)} files. Fix the cause and '
                          'run install again: it is safe to repeat.')
    journal.unlink()
    return written


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    merge = commands.add_parser('merge')
    merge.add_argument('--to', required=True, help='the tag to carry the patches to, e.g. 160.0.8171.0')
    merge.add_argument('--work', required=True, type=Path)
    merge.add_argument('--source', type=Path, default=ROOT / '.cache/chromium/src')
    merge.add_argument('--patches', type=Path, default=ROOT / 'chromium/patches')
    merge.add_argument('--provider', choices=('git', 'gitiles'), default='git')
    merge.add_argument('--no-fetch', action='store_true', help='the tag is already in the object store (git provider)')
    merge.add_argument('--no-overlay', action='store_true', help='skip the check of the upstream headers Crescent includes')
    merge.add_argument('--force', action='store_true', help='reuse a work folder that has files in it')
    check = commands.add_parser('verify')
    check.add_argument('--work', required=True, type=Path)
    check.add_argument('--source', type=Path, default=ROOT / '.cache/chromium/src')
    check.add_argument('--strict', action='store_true', help='also fail on lost or resurrected lines, and on files that could not be checked, that DIR/acknowledged.json does not '
                       'cover (a path maps to a note, or to {"note", "lost": [lines], "resurrected": [lines]} to cover exactly those lines), and when nothing was checked')
    install = commands.add_parser('install')
    install.add_argument('--work', required=True, type=Path)
    install.add_argument('--source', type=Path, default=ROOT / '.cache/chromium/src')
    install.add_argument('--allow-manual', action='store_true')
    args = parser.parse_args(argv)
    try:
        if args.command == 'verify':
            report = json.loads((args.work / 'report.json').read_text())
            provider = GitProvider(args.source, report['to']['commit'])
            skipped = []
            problems = verify(args.work, args.source, report['from']['revision'], provider.read, skipped)
            acknowledged = load_acknowledged(args.work / 'acknowledged.json')
            bad = [item for item in problems if item['markers'] or item['lost'] or item['resurrected']]
            unacknowledged = []
            for item in bad:
                entry = acknowledged.get(item['path'])
                new_lost, new_back = unacknowledged_lines(item, entry)
                if item['markers'] or new_lost or new_back:
                    unacknowledged.append(item)
                note = acknowledgement_note(entry)
                print(f"{item['path']} ({item['patch']}, {item['status']}): "
                      + ('CONFLICT MARKERS LEFT; ' if item['markers'] else '')
                      + f"{len(item['lost'])} of our lines not in the result, {len(item['resurrected'])} deleted lines back"
                      + (f"  [acknowledged: {note}]" if note else '')
                      + (f"  [{len(new_lost) + len(new_back)} line(s) NOT covered by the acknowledgement]"
                         if entry is not None and (new_lost or new_back) else ''))
                for line in item['lost'][:8]:
                    print('   missing :', line[:150])
                for line in item['resurrected'][:8]:
                    print('   restored:', line[:150])
            unchecked = [item for item in skipped if item[0] not in acknowledged]
            for path, patch, status, reason in skipped:
                print(f"{path} ({patch}, {status}): NOT CHECKED, {reason}"
                      + (f"  [acknowledged: {acknowledgement_note(acknowledged[path])}]" if path in acknowledged else ''))
            print(f"{len(problems)} resolved files checked, {len(bad)} with markers, lost or restored lines, "
                  f"{len(unacknowledged)} not acknowledged; {len(skipped)} files could not be checked, "
                  f"{len(unchecked)} of them not acknowledged.")
            if any(item['markers'] for item in problems):
                return 1
            if args.strict and not problems and skipped:
                print('Nothing was checked: every file the metric reads was skipped (re-run merge for a work folder made '
                      'before ours/ was kept).')
                return 1
            return 1 if args.strict and (unacknowledged or unchecked) else 0
        if args.command == 'install':
            written = run_install(args.work, args.source, args.allow_manual)
            print(f'Wrote {len(written)} files into {args.source}. Next: tools/export-chromium-patches.py')
            return 0
        pin = json.loads((ROOT / 'tools/chromium-target.json').read_text())
        if args.work.exists() and any(args.work.iterdir()) and not args.force:
            raise RebaseError(f'{args.work} is not empty (use --force to reuse it).')
        (args.work / INSTALL_JOURNAL).unlink(missing_ok=True)  # a reused work folder starts without an old install's journal
        if not has_commit(args.source, pin['revision']):
            raise RebaseError(f"The checkout has no {pin['revision']} (the pinned base).")
        if args.provider == 'git':
            if args.no_fetch:
                ref = f'refs/crescent/rebase/{args.to}'
                if not has_commit(args.source, ref):
                    raise RebaseError(f'{ref} is not in the object store: run without --no-fetch.')
                commit = git(args.source, 'rev-parse', ref + '^{commit}').stdout.decode().strip()
            else:
                print(f'Fetching {args.to} (depth 1) into {args.source}/.git ...', flush=True)
                commit = fetch_tag(args.source, args.to)
            provider = GitProvider(args.source, commit)
        else:
            commit = resolve_tag(args.to)
            provider = GitilesProvider(f'refs/tags/{args.to}', cache_dir=args.work / '.gitiles-cache')
        overlay = []
        if not args.no_overlay and args.provider == 'git':
            sys.path.insert(0, str(ROOT / 'tools'))
            from overlay_files import owned_files
            overlay = [str(p) for p in owned_files(ROOT).values()]
        patches = sorted(args.patches.glob('*.patch'))
        report = run_merge(args.source, patches, pin['revision'], provider.read, args.to, args.work, overlay,
                           commit=commit, base_version=pin['version'])
        print(describe(report))
        return 0
    except (RebaseError, ValueError) as error:
        print(f'error: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
