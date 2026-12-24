"""Checking and applying Crescent's Chromium patches as one stack.

The patches are a stack: a file two of them edit (one 0001 also edits) is
stacked, each later patch on the result of the earlier. `git apply a b` does not
check that, since a hunk of `b` whose context reaches a line `a` changed fails
even though `a` then `b` applies. So a stack is checked by simulating it in a
scratch copy of just the files it touches, one patch at a time, first to last to
apply and last to first to undo; only then is the real tree written. A file in
two patches, a stale patch left over, or a stack that doesn't hold is caught
before anything is written.
"""
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

_DIFF = re.compile(r'^diff --git a/(.+?) b/(.+)$', re.M)
_SIDE = re.compile(r'^(?:--- a/|\+\+\+ b/)(.+)$', re.M)
# Git for Windows ships with core.autocrlf on, which would write CRLF into patched files (the scratch folder has no settings of
# its own) and break stacked patches and digests. Chromium's paths also need core.longpaths there.
_GIT = ['git'] + (['-c', 'core.autocrlf=false', '-c', 'core.eol=lf', '-c', 'core.longpaths=true'] if os.name == 'nt' else [])


def files_of(patches):
    """The paths the patches touch: from `diff --git` lines (both sides of a rename or
    delete) and from plain `---`/`+++` headers, which the hand-written patches use."""
    names = set()
    for patch in patches:
        text = Path(patch).read_text(encoding='utf-8', errors='replace')
        if re.search(r'^diff --git "', text, re.M):
            # git quotes a path with spaces or non-ASCII characters; this reader does not decode them, and silently
            # skipping such a file would leave it out of every check.
            raise ValueError(f'{Path(patch).name} has a quoted path in a diff header, which is not supported')
        for old, new in _DIFF.findall(text):
            names.update((old, new))
        names.update(name.strip() for name in _SIDE.findall(text))
    return sorted(names)


def _safe_names(names):
    """Raises ValueError for a path in a patch that is absolute, climbs out with `..`, or has an empty part: `git apply` in a
    scratch folder (no repository around it) would skip it and exit 0, and copying it would write outside the folder."""
    for name in names:
        windows = os.name == 'nt' and ('\\' in name or ':' in name)  # a backslash climbs like a slash there, and C:x leaves too
        if not name or name.startswith('/') or '\0' in name or windows or any(part in ('', '.', '..') for part in name.split('/')):
            raise ValueError(f'Unsafe path in a patch: {name!r}')


def _git_apply(cwd, patch, reverse):
    # git runs in `cwd` (a scratch folder, or the checkout): a relative patch path would be looked for there
    command = _GIT + ['apply'] + (['--reverse'] if reverse else []) + [str(Path(patch).resolve())]
    return subprocess.run(command, cwd=cwd, capture_output=True, text=True, encoding='utf-8', errors='replace')


def check(source, patches, reverse=False):
    """(True, '') when the stack applies to `source` (or, with `reverse`, can be undone
    from it): simulated in a scratch copy of the files it touches. Otherwise
    (False, the patch that broke and git's message)."""
    patches = list(patches)
    source = Path(source)
    try:
        _safe_names(files_of(patches))
    except ValueError as error:
        return False, str(error)
    with tempfile.TemporaryDirectory(prefix='crescent-patch-check-') as scratch:
        for name in files_of(patches):
            path = source / name
            if path.is_file():
                target = Path(scratch) / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)
        for patch in (reversed(patches) if reverse else patches):
            result = _git_apply(scratch, patch, reverse)
            if result.returncode:
                return False, f'{Path(patch).name}: {result.stderr.strip()}'
    return True, ''


def apply(source, patches):
    """Applies the stack to `source`, first to last; call `check` first. Returns
    (True, '') or (False, the failing patch and message)."""
    for patch in patches:
        result = subprocess.run(_GIT + ['-C', str(source), 'apply', str(Path(patch).resolve())],
                                capture_output=True, text=True, encoding='utf-8', errors='replace')
        if result.returncode:
            return False, f'{Path(patch).name}: {result.stderr.strip()}'
    return True, ''


def unapply(source, patches):
    """Undoes the stack in `source`, last patch to first, as one unit: nothing is touched unless the whole stack
    reverse-applies (`check` with `reverse`), so a half-undone tree is never left. Files the stack added are removed
    by their patches. Returns (True, '') or (False, the failing patch and message)."""
    patches = list(patches)
    ok, message = check(source, patches, reverse=True)
    if not ok:
        return False, message
    undone = []
    for patch in reversed(patches):
        result = _git_apply(source, patch, True)
        if result.returncode:  # not expected after `check`
            failure = f'{Path(patch).name}: {result.stderr.strip()}'
            # Never leave a half-undone tree: put back what was undone, last undone first.
            for earlier in reversed(undone):
                if _git_apply(source, earlier, False).returncode:
                    failure += f' (and {Path(earlier).name} could not be put back: the tree is half-undone)'
                    break
            return False, failure
        undone.append(patch)
    return True, ''


def patched_files(patches, read_base):
    """{path: bytes, or None where the stack deletes the file} after the stack, computed in a scratch folder from
    `read_base(path)` (the file's bytes at the base revision, None when it does not exist there). The checkout is never
    read, so it can be in any state. Raises ValueError when a patch does not apply to the base."""
    patches = list(patches)
    names = files_of(patches)
    _safe_names(names)
    with tempfile.TemporaryDirectory(prefix='crescent-patched-') as scratch:
        for name in names:
            data = read_base(name)
            if data is not None:
                target = Path(scratch) / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
        for patch in patches:
            result = _git_apply(scratch, patch, False)
            if result.returncode:
                raise ValueError(f'{Path(patch).name} does not apply to the base: {result.stderr.strip()}')
        final = {}
        for name in names:
            path = Path(scratch) / name
            final[name] = path.read_bytes() if path.is_file() else None
        return final


def applied_prefix(source, patches):
    """How many of `patches`, from the first, are applied to the checkout, with the
    rest applying on top; None when the tree is in no such state (a patch missing
    from the middle, a conflict, a partly applied patch)."""
    patches = list(patches)
    for count in range(len(patches), -1, -1):
        applied, pending = patches[:count], patches[count:]
        if applied and not check(source, applied, reverse=True)[0]:
            continue
        if pending and not check(source, pending)[0]:
            continue
        return count
    return None
